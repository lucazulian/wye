// predict/server: gets llama-server and a model, and keeps one server running for every
// Wye window. Headless.
//
// Everything slow happens on a thread of its own: downloading (curl, resumed after an
// interruption, checked against a pinned SHA-256 before anything is opened), unpacking,
// starting the server on a Unix socket in a folder only the user can enter, and waiting
// for it to answer. The main thread polls. Windows share one server through lock files
// in <data>/run; the last one to leave stops it.
#ifndef WYE_PREDICT_SERVER_H
#define WYE_PREDICT_SERVER_H

#include "predict/predict.h"

#include <stdatomic.h>

typedef struct PredictServerOptions {
    const char *data_dir; // Wye's data folder
    const PredictSettings *settings;
    void (*wake)(void *user); // from the thread, when there is something to poll for
    void *user;
    // Tests: an address that stands for both hosts ("file:///folder"), and a model
    // that stands for the one named in the settings.
    const char *mirror;
    const PredictModel *model;
} PredictServerOptions;

typedef struct PredictServer PredictServer;

// Starts working towards a server that answers. Never NULL.
PredictServer *predict_server_start(const PredictServerOptions *options);
// Where it has got to. Once ready, `config` (may be NULL) is how to ask the server.
void predict_server_poll(PredictServer *s, PredictSetup *setup, PredictConfig *config);
// The server did not answer a request: look at it, and start it again if it is gone.
void predict_server_unreachable(PredictServer *s);
// Leaves. The server is stopped when no other window uses it.
void predict_server_stop(PredictServer *s);
// Where the server writes what goes wrong (never prompts).
const char *predict_server_log(const PredictServer *s);

// Downloads url to dest: resumes dest.part, checks the SHA-256, then renames. `need` is
// the space to have free beforehand (0: do not check); `free_space` replaces the measured
// one in tests (0: measure). False with the reason in `error`.
bool predict_fetch(const char *url, const char *dest, const char *sha256, u64 bytes, u64 need,
                   u64 free_space, atomic_bool *cancel, atomic_uint *percent, char *error,
                   usize cap);
bool predict_sha256_file(const char *path, char hex[65]);
// Whether the model's file is there already.
bool predict_model_present(const char *data_dir, const PredictModel *model);
// Removes every downloaded model, whole or partial. Returns the bytes freed.
u64 predict_delete_models(const char *data_dir);
// The memory of this machine in bytes, 0 when it cannot be told.
u64 predict_machine_memory(void);

#endif
