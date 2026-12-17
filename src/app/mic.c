// The microphone, shared: voice input and a screen recording each open it for themselves and
// each read every sample, from one device. The device is opened by the first of them, with the
// device it asks for, and closed when the last lets go.
//
// A script's WAV file (voice-audio) stands for the microphone: each user hears it from the
// start, as time passes from when it opened, then silence. A hidden window never opens a real
// device.
#include "app/app.h"
#include "record/record.h"
#include "voice/voice.h"

#include <stdlib.h>
#include <string.h>

_Static_assert(VOICE_RATE == RECORD_AUDIO_RATE, "voice input and recordings share one microphone");

// A user's samples are kept this long at most when it does not read them.
#define QUEUE_MAX (RECORD_AUDIO_RATE * 60)

typedef Array(i16) Samples;

typedef struct MicUser {
    bool open;
    Samples queue;
    usize head;       // the first sample not yet read
    u64 start_ms;     // when it opened: the script's audio plays from then
    usize script_pos; // how much of it this user has heard
} MicUser;

typedef struct Mic {
    bool device; // the real device is open,
    Window *on;  // on that window, whichever the project's App.win is later
    MicUser users[MIC_USERS];
    i16 *script;
    usize script_count;
} Mic;

void mic_init(App *app) {
    app->mic = calloc(1, sizeof *app->mic);
    ASSERT(app->mic);
}

void mic_shutdown(App *app) {
    Mic *m = app->mic;
    if (!m) return;
    for (u32 i = 0; i < MIC_USERS; i++) mic_close(app, i);
    free(m->script);
    free(m);
    app->mic = NULL;
}

static u64 now_ms(const App *app) {
    return app->now_ns / 1000000;
}

bool mic_open(App *app, u32 user, const char *device, bool *fell_back, char *error, usize cap) {
    Mic *m = app->mic;
    MicUser *u = &m->users[user];
    *fell_back = false;
    if (u->open) return true;
    if (!m->script && !m->device) {
        if (!window_audio_open(app->win->window, RECORD_AUDIO_RATE, device, fell_back, error,
                               cap))
            return false;
        m->device = true;
        m->on = app->win->window;
    }
    u->open = true;
    array_clear(&u->queue);
    u->head = 0;
    u->start_ms = now_ms(app);
    u->script_pos = 0;
    return true;
}

void mic_close(App *app, u32 user) {
    Mic *m = app->mic;
    if (!m) return;
    MicUser *u = &m->users[user];
    if (!u->open) return;
    u->open = false;
    array_free(&u->queue);
    u->head = 0;
    for (u32 i = 0; i < MIC_USERS; i++)
        if (m->users[i].open) return;
    if (m->device) window_audio_close(m->on);
    m->device = false;
    m->on = NULL;
}

void mic_window_closing(App *app, Window *window) {
    Mic *m = app->mic;
    if (!m || !m->device || m->on != window) return;
    // Its users stay open and hear nothing more; the next to open the microphone opens it on
    // a window that is there.
    window_audio_close(window);
    m->device = false;
    m->on = NULL;
}

bool mic_is_open(App *app, u32 user) {
    return app->mic && app->mic->users[user].open;
}

// What the device recorded since the last call, into the queue of every user that has it
// open.
static void pump(App *app) {
    Mic *m = app->mic;
    if (!m->device) return;
    i16 buf[4096];
    for (;;) {
        usize n = window_audio_read(m->on, buf, ARRAY_LEN(buf));
        if (!n) break;
        for (u32 i = 0; i < MIC_USERS; i++) {
            MicUser *u = &m->users[i];
            if (!u->open) continue;
            if (u->queue.len - u->head + n > QUEUE_MAX) u->head = u->queue.len; // not read: old
            if (u->head && u->head >= u->queue.len / 2) {
                // Keep the array from growing: move what is left to the front.
                memmove(u->queue.items, u->queue.items + u->head,
                        (u->queue.len - u->head) * sizeof(i16));
                u->queue.len -= u->head;
                u->head = 0;
            }
            array_append(&u->queue, buf, n);
        }
    }
}

usize mic_read(App *app, u32 user, i16 *out, usize cap) {
    Mic *m = app->mic;
    MicUser *u = &m->users[user];
    if (!u->open || !cap) return 0;
    if (m->script) {
        // The script's audio as a microphone would give it: as time passes, then silence.
        u64 due = (now_ms(app) - u->start_ms) * RECORD_AUDIO_RATE / 1000;
        usize n = due > u->script_pos ? (usize)MIN(due - u->script_pos, (u64)cap) : 0;
        for (usize i = 0; i < n; i++) {
            usize at = u->script_pos + i;
            out[i] = at < m->script_count ? m->script[at] : 0;
        }
        u->script_pos += n;
        return n;
    }
    pump(app);
    usize n = MIN(cap, u->queue.len - u->head);
    memcpy(out, u->queue.items + u->head, n * sizeof(i16));
    u->head += n;
    if (u->head == u->queue.len) {
        array_clear(&u->queue);
        u->head = 0;
    }
    return n;
}

void mic_set_script(App *app, i16 *samples, usize count) {
    Mic *m = app->mic;
    free(m->script);
    m->script = samples;
    m->script_count = count;
}
