// voice/server: gets a Whisper model and keeps whisper-server (whisper.cpp) running for one
// window. Headless.
//
// whisper-server is "server_path", or one installed by hand (Homebrew's whisper.cpp), or one
// Wye got before; otherwise Wye gets it into <data>/voice: whisper.cpp's release build where
// there is one (Linux), else compiled from its source with cmake (macOS). Downloads, the
// model's from Hugging Face too, are pinned and checked against their SHA-256 before use
// (predict_fetch). Everything slow
// happens on a thread of its own; the main thread polls. The server is a child of Wye,
// listening on 127.0.0.1 at a port nobody else had, and it ends with the window.
#ifndef WYE_VOICE_SERVER_H
#define WYE_VOICE_SERVER_H

#include "voice/voice.h"

typedef struct VoiceServerOptions {
    const char *data_dir; // Wye's data folder
    const VoiceSettings *settings;
    void (*wake)(void *user); // from the thread, when there is something to poll for
    void *user;
    // Tests: an address that stands for Hugging Face and GitHub ("file:///folder"), the
    // release build and the source that stand for the tables' (NULL: theirs), no release
    // build for this machine, no whisper-server from the PATH, and the cmake to run.
    const char *mirror;
    const VoiceServerBuild *build, *source;
    bool no_release, no_path;
    const char *cmake;
} VoiceServerOptions;

// Where whisper-server comes from.
typedef enum VoiceServerWay {
    VOICE_WAY_GIVEN,     // "server_path"
    VOICE_WAY_INSTALLED, // got by Wye before, in <data>/voice
    VOICE_WAY_FOUND,     // on the PATH or in the usual folders (Homebrew's whisper.cpp)
    VOICE_WAY_DOWNLOAD,  // whisper.cpp's release build for this machine (Linux)
    VOICE_WAY_BUILD,     // compiled from whisper.cpp's source with cmake (macOS)
    VOICE_WAY_NONE,      // none of those: it has to be installed by hand
} VoiceServerWay;

typedef struct VoicePlan {
    VoiceServerWay way;
    u64 server_bytes; // to download for whisper-server
    u64 model_bytes;  // to download for the model; 0 when it is there, or the person's own
} VoicePlan;

// What starting the server would take, without doing any of it: what the person is asked
// about before a download or a build. Looks at files and the PATH only.
void voice_server_plan(const VoiceServerOptions *options, VoicePlan *out);

typedef struct VoiceServer VoiceServer;

// Starts working towards a server that answers. Never NULL.
VoiceServer *voice_server_start(const VoiceServerOptions *options);
// Where it has got to; once ready, `url` is where to send audio (else empty).
void voice_server_poll(VoiceServer *s, VoiceSetup *setup, char *url, usize cap);
// A request failed: look at the server, and start it again if it is gone.
void voice_server_unreachable(VoiceServer *s);
// Where the server writes what it does.
const char *voice_server_log(const VoiceServer *s);
// Stops the server and frees everything.
void voice_server_stop(VoiceServer *s);

// Whether the model's file is downloaded already.
bool voice_model_present(const char *data_dir, const VoiceModel *model);
// Removes every downloaded Whisper model, whole or partial. Returns the bytes freed.
u64 voice_delete_models(const char *data_dir);

#endif
