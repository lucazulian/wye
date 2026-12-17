// Voice input: the front end of src/voice. It records the microphone while the person
// dictates or gives a command, sends what was said to the recogniser, and then types the
// text where the keyboard is, or runs the command it names. The status bar shows that it is
// listening; the shortcut held down is push-to-talk, pressed and let go it starts and stops.
#include "app/app.h"
#include "platform/os.h"
#include "platform/process.h"
#include "voice/server.h"
#include "voice/voice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum Mode { MODE_NONE, MODE_DICTATE, MODE_COMMAND } Mode;

enum { ASK_NOTHING, ASK_DOWNLOAD, ASK_DELETE, ASK_BREW };

// A choice made from a list, kept in the data folder: it wins over its setting while the
// setting is still what it was when the choice was made (`over`), so that editing the setting
// afterwards takes effect.
typedef struct Choice {
    bool set;
    char value[WINDOW_DEVICE_NAME], over[WINDOW_DEVICE_NAME];
} Choice;

typedef struct Voice {
    VoiceSettings settings;
    VoiceServer *server;   // the whisper engine's, from the first use on
    char server_model[48]; // the model it was started with
    VoiceSetup setup;
    char url[256];
    // Recording.
    Mode mode; // MODE_NONE when not listening
    VoiceListener listener;
    bool mic;            // the microphone is open (else the script's audio is played)
    u64 listen_start_ms; // for the script's audio, which arrives as time passes
    usize script_pos;
    i16 *script_audio; // a script's stand-in for the microphone
    usize script_count;
    u32 key;    // the shortcut that started the recording, for push-to-talk
    u64 key_ms; // when it went down
    u32 pressed_key;
    // After it.
    ByteBuf wav; // audio waiting for the server to be ready
    Mode wav_mode;
    VoiceCall *call;
    Mode call_mode;
    Mode asked_mode; // what to start once the download is agreed to
    u32 pending;     // ASK_*
    bool download_agreed;
    u32 heard; // transcripts received
    char text[512], result[256];
    char status[96];
    int tone;
    // The microphone and the language chosen from a list, kept in the data folder.
    Choice mic_choice, lang_choice;
    char devices[16][WINDOW_DEVICE_NAME]; // as last offered
    char mic_note[200];                   // why the microphone recording is not the one chosen
} Voice;

static void wake_window(void *user) {
    platform_wake();
}

static u64 now_ms(App *app) {
    return app->now_ns / 1000000;
}

static char *data_dir(Arena *arena) {
    return str_cstr(arena, config_data_dir(arena));
}

static void say(App *app, const char *what) {
    snprintf(app->voice->result, sizeof app->voice->result, "%s", what);
}

// --- choices: the microphone and the language ----------------------------------------------

static char *choices_path(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/voice/choices.json", data_dir(arena)));
}

static void choice_read(const JsonValue *o, Choice *c) {
    *c = (Choice){0};
    if (!o || o->type != JSON_OBJECT) return;
    Str value = json_str(json_get(o, "value"), S("")), over = json_str(json_get(o, "over"), S(""));
    if (value.len >= sizeof c->value || over.len >= sizeof c->over) return;
    c->set = true;
    memcpy(c->value, value.ptr, value.len);
    memcpy(c->over, over.ptr, over.len);
}

static void choices_load(Voice *v) {
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    const JsonValue *o = os_read_file(scratch.arena, choices_path(scratch.arena), &json)
                             ? json_parse(scratch.arena, json, NULL)
                             : NULL;
    choice_read(json_get(o, "microphone"), &v->mic_choice);
    choice_read(json_get(o, "language"), &v->lang_choice);
    scratch_end(scratch);
}

static void choice_write(JsonWriter *w, const char *key, const Choice *c) {
    if (!c->set) return;
    json_key(w, key);
    json_begin_object(w);
    json_key(w, "value");
    json_write_str(w, str_from_cstr(c->value));
    json_key(w, "over");
    json_write_str(w, str_from_cstr(c->over));
    json_end_object(w);
}

static void choices_save(const Voice *v) {
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = data_dir(scratch.arena);
    os_make_dir(dir);
    os_make_dir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice", dir)));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    choice_write(&w, "microphone", &v->mic_choice);
    choice_write(&w, "language", &v->lang_choice);
    json_end_object(&w);
    os_write_file(choices_path(scratch.arena), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}

static void choose(Voice *v, Choice *c, const char *value, const char *setting) {
    c->set = true;
    snprintf(c->value, sizeof c->value, "%s", value);
    snprintf(c->over, sizeof c->over, "%s", setting);
    choices_save(v);
}

static const char *chosen(const Choice *c, const char *setting) {
    return c->set && !strcmp(c->over, setting) ? c->value : setting;
}

// The device to record from; "" for the system's default.
static const char *microphone(const Voice *v) {
    return chosen(&v->mic_choice, v->settings.microphone);
}

// The language to transcribe: "auto" or a code.
static const char *language(const Voice *v) {
    return chosen(&v->lang_choice, v->settings.language);
}

// The model for the language spoken: its own from "models", else "model".
static const char *model(const Voice *v) {
    return voice_model_for(&v->settings, language(v));
}

// The settings as the server is to run with them: the language chosen, and its model. A copy
// that shares the phrases: never freed.
static VoiceSettings current_settings(const Voice *v) {
    VoiceSettings s = v->settings;
    snprintf(s.model, sizeof s.model, "%s", model(v));
    snprintf(s.language, sizeof s.language, "%s", language(v));
    return s;
}

// Opens the microphone; false, with the status bar saying why, when it cannot be.
static bool open_mic(App *app) {
    Voice *v = app->voice;
    char error[200];
    bool fell_back;
    const char *name = microphone(v);
    if (!window_audio_open(app->win->window, VOICE_RATE, name, &fell_back, error, sizeof error)) {
        app_set_status(app, "voice: %s", error);
        return false;
    }
    v->mic_note[0] = 0;
    if (fell_back) {
        snprintf(v->mic_note, sizeof v->mic_note,
                 "\"%s\" is not connected: the default microphone records", name);
        app_set_status(app, "voice: %s", v->mic_note);
    }
    return true;
}

// --- the server -------------------------------------------------------------------------

static void stop_server(App *app) {
    Voice *v = app->voice;
    voice_server_stop(v->server);
    v->server = NULL;
    v->setup = (VoiceSetup){0};
    v->url[0] = 0;
    v->server_model[0] = 0;
}

static void start_server(App *app) {
    Voice *v = app->voice;
    if (v->server || v->settings.engine != VOICE_ENGINE_WHISPER) return;
    ArenaMark scratch = scratch_begin(NULL);
    VoiceSettings s = current_settings(v);
    VoiceServerOptions o = {
        .data_dir = data_dir(scratch.arena), .settings = &s, .wake = wake_window, .user = app};
    v->server = voice_server_start(&o);
    snprintf(v->server_model, sizeof v->server_model, "%s", s.model);
    scratch_end(scratch);
}

static void ask(App *app, u32 about, const char *title, const char *yes);

static void megabytes(u64 bytes, char *out, usize cap) {
    snprintf(out, cap, "%.0f MB", (double)bytes / 1e6);
}

// What the first start needs that is not there: a question for the person, or false when
// nothing has to be agreed to. A download or a build is said with its size first; with no
// way to get whisper-server, Homebrew is offered when it is there.
static bool ask_setup(App *app, Mode mode) {
    Voice *v = app->voice;
    if (v->settings.engine != VOICE_ENGINE_WHISPER || v->download_agreed || v->server) return false;
    ArenaMark scratch = scratch_begin(NULL);
    VoiceSettings s = current_settings(v);
    VoiceServerOptions o = {.data_dir = data_dir(scratch.arena), .settings = &s};
    VoicePlan plan;
    voice_server_plan(&o, &plan);
    bool brew = plan.way == VOICE_WAY_NONE && v->settings.download &&
                process_find(scratch.arena, "brew") != NULL;
    scratch_end(scratch);
    const VoiceModel *m = voice_model_find(str_from_cstr(s.model));
    char title[300], server[32], model[32];
    megabytes(plan.server_bytes, server, sizeof server);
    megabytes(plan.model_bytes, model, sizeof model);
    v->asked_mode = mode;
    if (brew) {
        ask(app, ASK_BREW,
            "Voice input needs whisper-server, which is not installed. Install whisper.cpp with "
            "Homebrew, in a terminal?",
            "Install with Homebrew");
        return true;
    }
    if (plan.way == VOICE_WAY_DOWNLOAD) {
        if (plan.model_bytes)
            snprintf(title, sizeof title,
                     "Voice input runs Whisper on this machine: whisper-server (%s) and the model "
                     "%s (%s) are downloaded.",
                     server, m ? m->name : "", model);
        else
            snprintf(title, sizeof title,
                     "Voice input runs Whisper on this machine: whisper-server is a download of "
                     "%s.",
                     server);
        ask(app, ASK_DOWNLOAD, title, "Download and listen");
        return true;
    }
    if (plan.way == VOICE_WAY_BUILD) {
        snprintf(title, sizeof title,
                 "Voice input runs Whisper on this machine: whisper-server is built from its "
                 "source (a download of %s, then about a minute with cmake)%s%s%s%s.",
                 server, plan.model_bytes ? ", and the model " : "",
                 plan.model_bytes && m ? m->name : "", plan.model_bytes ? " is a download of " : "",
                 plan.model_bytes ? model : "");
        ask(app, ASK_DOWNLOAD, title, "Build and listen");
        return true;
    }
    if (plan.model_bytes && plan.way != VOICE_WAY_NONE) {
        snprintf(title, sizeof title,
                 "Voice input runs Whisper on this machine: the model %s is a download of %s.",
                 m ? m->name : "", model);
        ask(app, ASK_DOWNLOAD, title, "Download and listen");
        return true;
    }
    return false; // nothing to download, or nothing Wye can do: the server says why
}

// --- recording ---------------------------------------------------------------------------

static void close_source(App *app) {
    Voice *v = app->voice;
    if (v->mic) window_audio_close(app->win->window);
    v->mic = false;
}

static void cancel(App *app) {
    Voice *v = app->voice;
    close_source(app);
    if (v->mode) voice_listener_free(&v->listener);
    v->mode = MODE_NONE;
    v->key = 0;
    array_free(&v->wav);
    v->wav_mode = MODE_NONE;
    voice_call_free(v->call);
    v->call = NULL;
    v->call_mode = MODE_NONE;
    app->dirty = true;
}

static bool available(App *app) {
    Voice *v = app->voice;
    if (v->settings.error[0]) {
        app_set_status(app, "voice: %s", v->settings.error);
        return false;
    }
    if (!v->settings.enabled) {
        app_set_status(app, "voice input is off: set \"voice\": {\"enabled\": true} in settings");
        return false;
    }
    return true;
}

static void download_answer(App *app, const PickItem *item, Str text);

static void ask(App *app, u32 about, const char *title, const char *yes) {
    const char *choices[] = {yes, "Cancel"};
    app->voice->pending = about;
    app_ask(app, title, choices, 2, download_answer);
}

static void start(App *app, Mode mode) {
    Voice *v = app->voice;
    if (!available(app)) return;
    if (v->call || v->wav.len) {
        app_set_status(app, "voice: still transcribing what was said");
        return;
    }
    // The language spoken wants another model than the server has: a server for that one,
    // after asking about its download as for the first.
    if (v->server && !v->settings.model_path[0] && strcmp(v->server_model, model(v)) != 0) {
        stop_server(app);
        v->download_agreed = false;
    }
    if (ask_setup(app, mode)) return;
    start_server(app);
    if (!v->script_audio) {
        if (!open_mic(app)) return;
        v->mic = true;
    }
    voice_listener_init(&v->listener, v->settings.silence_ms, v->settings.max_seconds);
    v->mode = mode;
    v->listen_start_ms = now_ms(app);
    v->script_pos = 0;
    v->key = v->pressed_key;
    v->key_ms = now_ms(app);
    say(app, mode == MODE_DICTATE ? "listening for dictation" : "listening for a command");
    app->dirty = true;
}

static Str vocabulary(App *app, Arena *arena) {
    Voice *v = app->voice;
    Tab *t = app_text_tab(app);
    if (!v->settings.vocabulary || !t) return (Str){0};
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 len = rope_len(rope), cursor = editor_primary(t->ed).start;
    u32 from = cursor > 4000 ? cursor - 4000 : 0, to = MIN(len, cursor + 4000);
    char *bytes = arena_push(arena, to - from + 1, 1);
    rope_read(rope, from, to, bytes);
    return voice_vocabulary(arena, (Str){bytes, to - from}, cursor - from);
}

static void send(App *app) {
    Voice *v = app->voice;
    ArenaMark scratch = scratch_begin(NULL);
    VoiceRequest req = {.engine = v->settings.engine,
                        .model = str_from_cstr(v->settings.api_model),
                        .language = str_from_cstr(language(v)),
                        .prompt = vocabulary(app, scratch.arena),
                        .wav = (Str){(const char *)v->wav.items, v->wav.len}};
    if (v->settings.engine == VOICE_ENGINE_API) {
        req.url = str_from_cstr(v->settings.api_url);
        const char *key = v->settings.api_key_env[0] ? getenv(v->settings.api_key_env) : NULL;
        if (v->settings.api_key_env[0] && (!key || !*key)) {
            app_set_status(app, "voice: $%s is not set", v->settings.api_key_env);
            array_free(&v->wav);
            scratch_end(scratch);
            return;
        }
        req.api_key = key ? str_from_cstr(key) : (Str){0};
    } else {
        req.url = str_from_cstr(v->url);
    }
    v->call = voice_call_start(&req, wake_window, app);
    v->call_mode = v->wav_mode;
    array_free(&v->wav);
    v->wav_mode = MODE_NONE;
    say(app, "transcribing");
    scratch_end(scratch);
}

// The recording is over: the speech in it goes to the recogniser.
static void finish(App *app) {
    Voice *v = app->voice;
    Mode mode = v->mode;
    close_source(app);
    v->mode = MODE_NONE;
    v->key = 0;
    if (!voice_listener_heard(&v->listener)) {
        voice_listener_free(&v->listener);
        app_set_status(app, "voice: nothing was heard");
        say(app, "nothing heard");
        app->dirty = true;
        return;
    }
    usize start_at, count;
    voice_listener_speech(&v->listener, &start_at, &count);
    array_clear(&v->wav);
    voice_wav_encode(v->listener.samples.items + start_at, count, VOICE_RATE, &v->wav);
    voice_listener_free(&v->listener);
    v->wav_mode = mode;
    if (v->settings.engine == VOICE_ENGINE_API || v->url[0])
        send(app);
    else
        say(app, "waiting for the server");
    app->dirty = true;
}

static void listen_tick(App *app) {
    Voice *v = app->voice;
    i16 buf[4096];
    VoiceListen state = VOICE_LISTEN_GOING;
    for (;;) {
        usize n = 0;
        if (v->mic) {
            n = window_audio_read(app->win->window, buf, ARRAY_LEN(buf));
        } else {
            // The script's audio as a microphone would give it: as time passes, then silence.
            u64 due = (now_ms(app) - v->listen_start_ms) * VOICE_RATE / 1000;
            if (due > v->script_pos) n = (usize)MIN(due - v->script_pos, ARRAY_LEN(buf));
            for (usize i = 0; i < n; i++) {
                usize at = v->script_pos + i;
                buf[i] = at < v->script_count ? v->script_audio[at] : 0;
            }
            v->script_pos += n;
        }
        if (!n) break;
        state = voice_listener_feed(&v->listener, buf, n);
        if (state != VOICE_LISTEN_GOING) break;
    }
    app->dirty = true; // the time and the level shown
    if (state == VOICE_LISTEN_NOTHING) {
        cancel(app);
        app_set_status(app, "voice: nothing was heard");
        say(app, "nothing heard");
    } else if (state != VOICE_LISTEN_GOING) {
        finish(app);
    }
}

// --- what was said -----------------------------------------------------------------------

// The character before the cursor of the editor with the keyboard; 0 at the start, 'a' for
// any letter beyond ASCII.
static u32 before_cursor(App *app) {
    Editor *ed = app_focused_editor(app);
    if (!ed) return 0;
    const Rope *rope = buf_text(editor_buffer(ed));
    u32 at = editor_primary(ed).start;
    if (!at || at > rope_len(rope)) return 0;
    char c;
    rope_read(rope, at - 1, at, &c);
    return (u8)c < 0x80 ? (u8)c : 'a';
}

static void to_agent(App *app, const char *text) {
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app_type_text(app, str_from_cstr(text));
    app_run_action(app, "agent-send");
}

static void run_command(App *app, Str transcript) {
    Voice *v = app->voice;
    VoiceCommand c;
    voice_command_parse(transcript, &v->settings, app_action_exists, &c);
    switch (c.kind) {
    case VOICE_CMD_NONE:
        say(app, "nothing heard");
        app_set_status(app, "voice: nothing was heard");
        return;
    case VOICE_CMD_ACTION:
        if (!app_action_exists(c.action)) {
            snprintf(v->result, sizeof v->result, "no action %s", c.action);
            app_set_status(app, "voice: there is no action \"%s\"", c.action);
            return;
        }
        app_run_action(app, c.action);
        if (c.text[0]) app_type_text(app, str_from_cstr(c.text));
        if (c.then[0] && app_action_exists(c.then)) app_run_action(app, c.then);
        snprintf(v->result, sizeof v->result, "%s%s%s", c.action, c.text[0] ? " " : "", c.text);
        app_set_status(app, "voice: \"%.*s\" -> %s", (int)MIN(transcript.len, 80), transcript.ptr,
                       c.action);
        return;
    case VOICE_CMD_TYPE:
    case VOICE_CMD_AGENT:
    case VOICE_CMD_UNKNOWN:
        break;
    }
    if (c.kind == VOICE_CMD_TYPE) {
        ArenaMark scratch = scratch_begin(NULL);
        app_type_text(app,
                      voice_dictation(scratch.arena, str_from_cstr(c.text), before_cursor(app)));
        scratch_end(scratch);
        snprintf(v->result, sizeof v->result, "typed %s", c.text);
        return;
    }
    if (c.kind == VOICE_CMD_AGENT ||
        (c.kind == VOICE_CMD_UNKNOWN && v->settings.fallback == VOICE_FALLBACK_AGENT)) {
        to_agent(app, c.text);
        snprintf(v->result, sizeof v->result, "agent %s", c.text);
        return;
    }
    if (v->settings.fallback == VOICE_FALLBACK_PALETTE) {
        app_run_action(app, "command-palette");
        app_type_text(app, str_from_cstr(c.text));
        snprintf(v->result, sizeof v->result, "palette %s", c.text);
        return;
    }
    snprintf(v->result, sizeof v->result, "not understood %s", c.text);
    app_set_status(app, "voice: no command is \"%s\"", c.text);
}

static void heard(App *app, Mode mode, Str text) {
    Voice *v = app->voice;
    v->heard++;
    snprintf(v->text, sizeof v->text, "%.*s", (int)MIN(text.len, sizeof v->text - 1), text.ptr);
    if (mode == MODE_COMMAND) {
        run_command(app, text);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = voice_dictation(scratch.arena, text, before_cursor(app));
    if (typed.len) {
        app_type_text(app, typed);
        say(app, "typed");
    } else {
        say(app, "nothing heard");
        app_set_status(app, "voice: nothing was heard");
    }
    scratch_end(scratch);
}

static void call_tick(App *app) {
    Voice *v = app->voice;
    ArenaMark scratch = scratch_begin(NULL);
    Str text, error;
    if (voice_call_poll(v->call, scratch.arena, &text, &error)) {
        Mode mode = v->call_mode;
        bool answered = voice_call_status(v->call) != 0;
        voice_call_free(v->call);
        v->call = NULL;
        v->call_mode = MODE_NONE;
        if (error.len) {
            snprintf(v->result, sizeof v->result, "failed: %.*s", (int)MIN(error.len, 200),
                     error.ptr);
            app_set_status(app, "voice: %.*s", STR_ARG(error));
            // A server that does not answer at all is looked at, and started again if gone.
            if (v->server && !answered) voice_server_unreachable(v->server);
        } else {
            heard(app, mode, text);
        }
        app->dirty = true;
    }
    scratch_end(scratch);
}

// --- the status bar ----------------------------------------------------------------------

static void update_status(App *app) {
    Voice *v = app->voice;
    char s[96] = "";
    int tone = 0;
    if (!v->settings.enabled && !v->settings.error[0]) {
        // Nothing to show.
    } else if (v->settings.error[0]) {
        snprintf(s, sizeof s, "Voice: settings");
        tone = 2;
    } else if (v->mode) {
        u32 secs = voice_listener_ms(&v->listener) / 1000;
        snprintf(s, sizeof s, "%s %u:%02u", v->mode == MODE_DICTATE ? "Dictating" : "Listening",
                 secs / 60, secs % 60);
        tone = 2;
    } else if (v->call) {
        snprintf(s, sizeof s, "Transcribing...");
    } else if (v->setup.state == VOICE_SETUP_DOWNLOADING) {
        snprintf(s, sizeof s, "Voice: downloading %s %u%%", v->setup.message, v->setup.percent);
        tone = 1;
    } else if (v->setup.state == VOICE_SETUP_BUILDING) {
        snprintf(s, sizeof s, "Voice: building whisper-server");
        tone = 1;
    } else if (v->setup.state == VOICE_SETUP_STARTING) {
        snprintf(s, sizeof s, "Voice: starting");
        tone = 1;
    } else if (v->setup.state == VOICE_SETUP_FAILED) {
        snprintf(s, sizeof s, "Voice: failed");
        tone = 2;
    } else {
        snprintf(s, sizeof s, "Voice");
        tone = 1;
    }
    if (strcmp(s, v->status) != 0 || tone != v->tone) app->dirty = true;
    snprintf(v->status, sizeof v->status, "%s", s);
    v->tone = tone;
}

// --- the application's calls -------------------------------------------------------------

void voice_init(App *app) {
    Voice *v = calloc(1, sizeof *v);
    ASSERT(v);
    app->voice = v;
    voice_settings_parse(NULL, &v->settings);
    choices_load(v);
    // The built-in phrases name actions; one that is gone is a mistake of ours.
    for (u32 i = 0; i < voice_builtin_count(); i++) {
        const char *a = voice_builtin_action(i);
        if (a[0] && !app_action_exists(a))
            fprintf(stderr, "wye: voice phrase for a missing action \"%s\"\n", a);
    }
}

void voice_shutdown(App *app) {
    Voice *v = app->voice;
    if (!v) return;
    cancel(app);
    stop_server(app);
    voice_settings_free(&v->settings);
    free(v->script_audio);
    free(v);
    app->voice = NULL;
}

// Only the person's own settings turn this on: a project cannot.
void voice_configure(App *app, const JsonValue *settings) {
    Voice *v = app->voice;
    if (!v) return;
    VoiceSettings next;
    voice_settings_parse(json_get(settings, "voice"), &next);
    bool same = voice_settings_same_server(&next, &v->settings);
    voice_settings_free(&v->settings);
    v->settings = next;
    if (same) return;
    cancel(app);
    stop_server(app);
    v->download_agreed = false;
    if (v->settings.error[0]) app_set_status(app, "voice: %s", v->settings.error);
    app->dirty = true;
}

void voice_tick(App *app) {
    Voice *v = app->voice;
    if (!v) return;
    if (v->server) {
        VoiceSetupState before = v->setup.state;
        u32 percent = v->setup.percent;
        voice_server_poll(v->server, &v->setup, v->url, sizeof v->url);
        if (v->setup.state != before || v->setup.percent != percent) app->dirty = true;
        if (v->setup.state == VOICE_SETUP_FAILED && before != VOICE_SETUP_FAILED) {
            app_set_status(app, "voice: %s", v->setup.message);
            snprintf(v->result, sizeof v->result, "failed: %s", v->setup.message);
            array_free(&v->wav); // nothing will hear it
        }
    }
    if (v->mode) listen_tick(app);
    if (v->wav.len && v->url[0] && !v->call) send(app);
    if (v->call) call_tick(app);
    update_status(app);
}

u32 voice_wait_ms(App *app, u32 ms) {
    Voice *v = app->voice;
    return v && v->mode ? MIN(ms, 30) : ms;
}

bool voice_listening(App *app) {
    return app->voice && app->voice->mode != MODE_NONE;
}

bool voice_key_down(App *app, u32 key, bool repeat) {
    Voice *v = app->voice;
    if (!v) return false;
    // The shortcut held for push-to-talk repeats: that is not a second press.
    if (repeat && v->mode && v->key == key) return true;
    v->pressed_key = repeat ? 0 : key;
    return false;
}

void voice_key_dispatched(App *app) {
    if (app->voice) app->voice->pressed_key = 0;
}

// Push-to-talk: the shortcut held while speaking ends the recording when let go. A short
// press leaves it listening until the next press, or the silence.
void voice_key_up(App *app, u32 key) {
    Voice *v = app->voice;
    if (!v || !v->mode || !v->key || v->key != key) return;
    if (now_ms(app) - v->key_ms >= VOICE_HOLD_MS)
        finish(app);
    else
        v->key = 0;
}

const char *voice_status_text(App *app, int *tone) {
    Voice *v = app->voice;
    if (!v) return "";
    *tone = v->tone;
    return v->status;
}

bool voice_set_script_audio(App *app, const char *path) {
    Voice *v = app->voice;
    ArenaMark scratch = scratch_begin(NULL);
    Str data;
    bool ok = os_read_file(scratch.arena, path, &data);
    i16 *samples = NULL;
    usize count = 0;
    const char *error = "cannot read it";
    if (ok) ok = voice_wav_decode(data, &samples, &count, &error);
    scratch_end(scratch);
    if (!ok) {
        fprintf(stderr, "script: %s: %s\n", path, error);
        return false;
    }
    free(v->script_audio);
    v->script_audio = samples;
    v->script_count = count;
    return true;
}

Str voice_state_text(App *app, Arena *arena) {
    Voice *v = app->voice;
    static const char *const setups[] = {"off",      "downloading", "building",
                                         "starting", "ready",       "failed"};
    const char *state = v->mode == MODE_DICTATE   ? "listening dictation"
                        : v->mode == MODE_COMMAND ? "listening command"
                        : v->call                 ? "transcribing"
                        : v->wav.len              ? "waiting"
                                                  : "idle";
    const char *mic = microphone(v);
    return str_fmt(arena,
                   "state %s\nsetup %s%s%s\nheard %u\ntext %s\nresult %s\nmicrophone %s\n"
                   "language %s\nmodel %s\n",
                   state, setups[v->setup.state], v->setup.message[0] ? ": " : "", v->setup.message,
                   v->heard, v->text, v->result, mic[0] ? mic : "(default)", language(v),
                   v->settings.model_path[0] ? v->settings.model_path : model(v));
}

static void download_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Voice *v = app->voice;
    u32 about = v->pending;
    v->pending = ASK_NOTHING;
    if (item->ref != 0) return;
    if (about == ASK_DOWNLOAD) {
        v->download_agreed = true;
        start(app, v->asked_mode);
    } else if (about == ASK_BREW) {
        // In a terminal of the dock, where the person sees what it does and can stop it.
        terminal_run(app, "brew install whisper.cpp", S("brew install whisper.cpp"), NULL, NULL);
        app_set_status(app, "voice: when Homebrew is done, start dictating again");
    } else if (about == ASK_DELETE) {
        cancel(app);
        stop_server(app);
        ArenaMark scratch = scratch_begin(NULL);
        u64 freed = voice_delete_models(data_dir(scratch.arena));
        scratch_end(scratch);
        v->download_agreed = false;
        app_set_status(app, "voice: %.0f MB of models deleted", (double)freed / 1e6);
    }
}

static void microphone_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Voice *v = app->voice;
    if (item->ref > ARRAY_LEN(v->devices)) return;
    const char *name = item->ref == 0 ? "" : v->devices[item->ref - 1];
    choose(v, &v->mic_choice, name, v->settings.microphone);
    // A recording goes on from the new device.
    v->mic_note[0] = 0;
    if (v->mic) {
        window_audio_close(app->win->window);
        v->mic = open_mic(app);
        if (!v->mic) {
            cancel(app); // the status bar says why
            return;
        }
    }
    if (!v->mic_note[0])
        app_set_status(app, "voice: recording from %s", name[0] ? name : "the default microphone");
    app->dirty = true;
}

// The list of recording devices, the one in use marked, as a picker.
static void choose_microphone(App *app) {
    Voice *v = app->voice;
    u32 n = window_audio_devices(app->win->window, v->devices, ARRAY_LEN(v->devices));
    const char *current = microphone(v);
    array_clear(&app->win->picker.all);
    PickItem def = {.ref = 0};
    snprintf(def.label, sizeof def.label, "System Default%s", current[0] ? "" : " (in use)");
    snprintf(def.detail, sizeof def.detail, "follows the input chosen in the system's settings");
    array_push(&app->win->picker.all, def);
    bool listed = !current[0];
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i + 1};
        bool here = !strcmp(v->devices[i], current);
        listed |= here;
        snprintf(item.label, sizeof item.label, "%s%s", v->devices[i], here ? " (in use)" : "");
        array_push(&app->win->picker.all, item);
    }
    if (!listed)
        app_set_status(app, "voice: \"%s\" is not connected; the default microphone records",
                       current);
    picker_open_list(app, "Microphone for voice input", microphone_chosen);
}

// Languages Whisper knows, the ones most likely wanted first; the setting takes any code.
static const struct {
    const char *code, *name;
} k_languages[] = {
    {"auto", "Automatic"}, {"it", "Italiano"}, {"en", "English"},    {"es", "Español"},
    {"fr", "Français"},    {"de", "Deutsch"},  {"pt", "Português"},  {"nl", "Nederlands"},
    {"pl", "Polski"},      {"ro", "Română"},   {"sv", "Svenska"},    {"tr", "Türkçe"},
    {"el", "Ελληνικά"},    {"ru", "Русский"},  {"uk", "Українська"}, {"ar", "العربية"},
    {"hi", "हिन्दी"},       {"ja", "日本語"},   {"ko", "한국어"},     {"zh", "中文"},
};

static const char *spoken_name(const char *code) {
    for (u32 i = 0; i < ARRAY_LEN(k_languages); i++)
        if (!strcmp(k_languages[i].code, code)) return k_languages[i].name;
    return code;
}

// An English-only model (base.en, small.en) does not transcribe another language.
static bool english_only(const Voice *v) {
    const char *name = model(v);
    usize n = strlen(name);
    return v->settings.engine == VOICE_ENGINE_WHISPER && !v->settings.model_path[0] && n > 3 &&
           !strcmp(name + n - 3, ".en");
}

static void language_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Voice *v = app->voice;
    if (item->ref >= ARRAY_LEN(k_languages) + 1) return;
    // ref ARRAY_LEN: the language of the setting, which the table does not have.
    const char *code =
        item->ref < ARRAY_LEN(k_languages) ? k_languages[item->ref].code : v->settings.language;
    choose(v, &v->lang_choice, code, v->settings.language);
    if (english_only(v) && strcmp(code, "en") != 0)
        app_set_status(app,
                       "voice: the model %s knows only English; give this language a "
                       "multilingual one in \"models\", or change \"model\"",
                       model(v));
    else if (v->settings.engine == VOICE_ENGINE_WHISPER && !v->settings.model_path[0])
        app_set_status(app, "voice: transcribing in %s, with the model %s", spoken_name(code),
                       model(v));
    else
        app_set_status(app, "voice: transcribing in %s", spoken_name(code));
    app->dirty = true;
}

static void choose_language(App *app) {
    Voice *v = app->voice;
    const char *current = language(v);
    array_clear(&app->win->picker.all);
    bool listed = false;
    for (u32 i = 0; i < ARRAY_LEN(k_languages); i++) {
        bool here = !strcmp(k_languages[i].code, current);
        listed |= here;
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s%s", k_languages[i].name,
                 here ? " (in use)" : "");
        snprintf(item.detail, sizeof item.detail, "%s",
                 i == 0 ? "Whisper guesses it from the first seconds of each recording"
                        : k_languages[i].code);
        array_push(&app->win->picker.all, item);
    }
    if (!listed) {
        PickItem item = {.ref = ARRAY_LEN(k_languages)};
        snprintf(item.label, sizeof item.label, "%s (in use)", current);
        snprintf(item.detail, sizeof item.detail, "from the settings");
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Language for voice input", language_chosen);
}

const char *voice_model(App *app) {
    return app->voice ? model(app->voice) : "";
}

const char *voice_language(App *app) {
    return app->voice ? language(app->voice) : "auto";
}

const char *voice_microphone(App *app) {
    return app->voice ? microphone(app->voice) : "";
}

bool voice_action_enabled(App *app, const char *action) {
    Voice *v = app->voice;
    if (!strcmp(action, "voice-stop") || !strcmp(action, "voice-cancel"))
        return v && (v->mode || v->call || v->wav.len);
    if (!strcmp(action, "voice-restart")) return v && v->settings.enabled;
    return true;
}

void act_voice(App *app, int what, int b) {
    UNUSED(b);
    Voice *v = app->voice;
    if (!v) return;
    switch (what) {
    case VOICE_DICTATE:
    case VOICE_COMMAND: {
        Mode mode = what == VOICE_DICTATE ? MODE_DICTATE : MODE_COMMAND;
        if (v->mode == mode) {
            finish(app); // pressed again: done speaking
        } else if (v->mode) {
            v->mode = mode; // the other one: same recording, read the other way
            app->dirty = true;
        } else {
            start(app, mode);
        }
        break;
    }
    case VOICE_STOP:
        if (v->mode) finish(app);
        break;
    case VOICE_CANCEL:
        if (v->mode || v->call || v->wav.len) {
            cancel(app);
            say(app, "cancelled");
            app_set_status(app, "voice: cancelled");
        }
        break;
    case VOICE_RESTART:
        if (!available(app)) break;
        cancel(app);
        stop_server(app);
        start_server(app);
        app_set_status(app, v->server ? "voice: starting the server again" : "voice: restarted");
        break;
    case VOICE_DELETE_MODELS:
        ask(app, ASK_DELETE, "Delete every downloaded Whisper model?", "Delete");
        break;
    case VOICE_MICROPHONE:
        choose_microphone(app);
        break;
    case VOICE_LANGUAGE:
        choose_language(app);
        break;
    case VOICE_MENU: {
        f32 x = app->win->status_rect.x + app->win->status_rect.w - 300 * app->win->scale;
        for (u32 i = 0; i < app->win->status_count; i++)
            if (!strcmp(app->win->status_items[i].action, "voice-menu"))
                x = app->win->status_items[i].rect.x;
        menus_open_voice(app, x, app->win->status_rect.y, v->mode != MODE_NONE, microphone(v),
                         spoken_name(language(v)));
        break;
    }
    }
}
