// app/app_ai: part of app.h, which includes it at its end: the functions of the assistant and
// agents, their web, browsers and context, the control socket, edit predictions, the microphone,
// recording and voice input.
// Include app/app.h, not this file.
#ifndef WYE_APP_APP_AI_H
#define WYE_APP_APP_AI_H

#include "app/app.h"

// assistant.c: the inline assistant.
void act_inline_assist(App *app, int a, int b);
void act_inline_assist_cancel(App *app, int a, int b);
void inline_assist_tick(App *app);
bool inline_assist_busy(App *app);
void inline_assist_shutdown(App *app);
// agent.c: new text for a file, proposed as the agent's own changes are (Agent Changes, the
// lines tinted); NULL, or why it cannot be.
const char *agent_propose_file(App *app, const char *abs, Str text);
// The id of the thread shown; "" when there is none.
const char *agent_shown_thread(App *app);
// The person's message the panel's context menu was opened on, else their last one.
bool agent_menu_user_note(App *app, u32 *note);
// Puts a file back as a checkpoint has it: its text, and the deletion or new name proposed then.
// False when it could not be opened.
struct CheckpointFile;
bool agent_restore_file(App *app, const struct CheckpointFile *f);

// agent_web.c: the web for the agents: the rules about sites, the question about one.
struct SiteRules;
struct WebSearchConfig;
struct WebSearchProvider;
struct WebEnv;
void agent_web_configure(App *app, const JsonValue *settings);
void agent_web_shutdown(App *app);
// The person's rules and the project's, as the web tools are given them.
const struct SiteRules *agent_web_rules(App *app);
// The search service the person chose (ai.web.search) and those the extensions bring.
const struct WebSearchConfig *agent_web_search(App *app);
// The choices of the question about a site, "Deny" first; returns how many (4, or 2 in a folder
// that is not trusted, where no rule is kept). And what the one chosen does: "Always for This
// Project" and "Always" keep a rule. True when it allows the site.
u32 agent_web_site_choices(App *app, const char **choices);
bool agent_web_site_chosen(App *app, Str site, u32 choice);
// "agent-web-rules": the allowed and denied sites, the one chosen removed.
void act_agent_web_rules(App *app, int a, int b);
// For tests: the rules, as "project:a,b allowed:c denied:d".
Str agent_web_state(App *app, Arena *arena);
// The search service chosen, "(not there)" when it cannot search, and the providers the
// extensions bring: "brave providers:brave", for tests.
Str agent_web_search_state(App *app, Arena *arena);
// agent.c: whether the person trusted the project's folder, and the web of the thread shown.
bool agent_trusted(App *app);
// ai.browser.*: the browser program found on this machine and the size of its pages; NULL when
// it is turned off or there is none (agent_web_browser_why says which).
const char *agent_web_browser(App *app, u32 *width, u32 *height);
const char *agent_web_browser_why(App *app);
bool agent_web_browser_records(App *app);     // ai.browser.record
u32 agent_web_browser_idle_close(App *app);   // ai.browser.idle_close, seconds; 0: never
bool agent_web_browser_offered_out(App *app); // ai.browser.offer_to_external_agents

// A thread that has a browser, for the Browser tab (agent.c).
struct Browser;
typedef struct AgentBrowserThread {
    char id[40];
    char title[96];
    struct Browser *browser;
    const char *dir; // the thread's folder for it
    bool current;    // the thread shown in the agent panel
    bool working;    // its agent is at work
} AgentBrowserThread;
u32 agent_browser_threads(App *app, AgentBrowserThread *out, u32 cap);
// The thread's browser is ended and forgotten; its next call starts another.
void agent_browser_close_of(App *app, const char *id);
// A line added to a thread's conversation, for the person alone.
void agent_browser_note(App *app, const char *id, Str text);
const char *agent_current_thread(App *app); // the id of the thread shown; "" before it has one
// The environment a thread's tools run in, with its mode and its browser; NULL when no open
// thread has that id.
struct ToolEnv;
const struct ToolEnv *agent_thread_env(App *app, Str id);
// For a script: a thread's browser recorded or not, and ended. False with why.
bool agent_browser_record_of(App *app, const char *id, bool on, char *why, usize cap);
bool agent_browser_close_thread(App *app, const char *id, char *why, usize cap);
// control_mcp.c: `wye ctl mcp THREAD`, an MCP server on standard input and output that
// offers the browser's tools to an external agent, each call sent on to the control socket.
int control_mcp_main(const char *socket, const char *thread);
bool agent_following(App *app); // the editors follow the thread shown

// agent_browser.c: the Browser tab, and every thread's browser moved on once a frame.
enum {
    AGENT_BROWSER_SHOW,
    AGENT_BROWSER_TAKE_OVER,
    AGENT_BROWSER_SCREENSHOT,
    AGENT_BROWSER_RECORD,
    AGENT_BROWSER_CLOSE,
};
void act_agent_browser(App *app, int what, int b);
bool agent_browser_enabled(App *app, const char *action);
bool agent_browser_checked(App *app, const char *action);
bool agent_browser_is(const Tab *t);
void agent_browser_tick(App *app);
// A call of a browser, a picture or a recording's file is under way (scripted tests settle).
bool agent_browser_busy(App *app);
bool agent_browser_recording(App *app);
void agent_browser_tab_free(App *app, Tab *t);
// A thread is being deleted: what the tab and the recording hold of it is let go.
void agent_browser_thread_gone(App *app, const char *thread);
void agent_browser_shutdown(App *app);
void agent_browser_draw(App *app, Tab *t, RectF area);
void agent_browser_mouse_down(App *app, Tab *t, const Event *ev);
void agent_browser_mouse_up(App *app, Tab *t, f32 x, f32 y);
void agent_browser_mouse_move(App *app, f32 x, f32 y);
void agent_browser_scroll(App *app, Tab *t, const Event *ev);
// While the person has taken the page over: a key or typed text goes to the page alone.
bool agent_browser_takes_keys(App *app);
bool agent_browser_key(App *app, const Event *ev, bool down);
bool agent_browser_text(App *app, const Event *ev);
// The browsers of the threads and the tab, as text (scripted tests): the query "browser".
Str agent_browser_state(App *app, Arena *arena);
// The targets "browser-take-over", "browser-screenshot", "browser-record", "browser-system"
// and "browser-page X,Y" (a point of the page, in its points).
bool agent_browser_target(App *app, Str what, Str arg, RectF *out);

// agent_context.c: @-mentions, slash commands, the rules library, profiles and checkpoints.
void agent_context_configure(App *app, const JsonValue *settings);
void agent_context_tick(App *app);
bool agent_context_busy(App *app); // a page being fetched for a message
void agent_context_shutdown(App *app);
// A character was typed in the message box: '@' and '/' open their lists. True when one did.
bool agent_context_typed(App *app, Str s);
void act_agent_mention(App *app, int tab, int b);
void act_agent_slash(App *app, int a, int b);
void act_agent_rules_library(App *app, int a, int b);
void act_agent_new_rule(App *app, int a, int b);
void act_agent_toggle_default_rule(App *app, int a, int b);
void act_agent_profile(App *app, int a, int b);
void act_agent_reasoning(App *app, int a, int b);
void act_mcp_servers(App *app, int sign_out, int b);
void act_agent_restore_checkpoint(App *app, int a, int b);
// The profile chosen and the person's default rules, into a thread's tools (agent.c
// agent_env_apply).
struct ToolEnv;
void agent_profile_apply(App *app, struct ToolEnv *env);
const char *agent_profile_name(App *app);
// "Profile: Ask" for the panel; "" for a profile that offers every tool.
const char *agent_profile_label(App *app);
u32 agent_default_rule_count(App *app);
// A file of the rules library was saved: the rules are read again.
void agent_context_rules_changed(App *app);
// The agent of `thread` is about to change a file: what it is now, for the checkpoints.
void agent_checkpoint_touch(App *app, const char *thread, const char *abs, bool existed, Str text,
                            bool deleting, const char *to);
// The messages from `note` on were taken out of a thread (an edited message sent again).
void agent_checkpoints_forget(App *app, const char *thread, u32 note);
bool agent_context_query(App *app, Str name, Str arg, Arena *arena, Str *out);

// agent.c: inline completions and the agent panel.
void agent_init(App *app);
void agent_shutdown(App *app);
void agent_configure(App *app, const JsonValue *settings);
// Opens again the threads that were open when the project was last closed (their files are
// under config_threads_dir). Call once the settings are read.
void agent_restore_threads(App *app);
void agent_tick(App *app);
// What of an agent's place in this document is drawn now (OpenDoc.agent_mark): false when
// nothing is.
bool agent_mark_of(App *app, const OpenDoc *od, AgentMark *out);
// A document was read again from disk while it had no unsaved changes; `before` is its text
// until then. When an agent at work said it changes that file, what changed is its doing:
// marked, and gone to when it is followed.
void agent_disk_changed(App *app, OpenDoc *od, const Rope *before);
// The label of an agent's place over a view just drawn (EditorView.agent_label_shown).
void agent_label_draw(App *app, const EditorView *view, RectF clip);
// About how many bytes the agent's threads hold: their conversations and the rows laid out
// from them. For the performance panel.
usize agent_memory(App *app);
// What the agent's threads are doing, the most pressing first: one that asks
// outranks one at work. For marks outside the panel.
typedef enum AgentActivity { AGENT_IDLE, AGENT_WORKING, AGENT_ASKING } AgentActivity;
AgentActivity agent_activity(App *app);
// From 0 to 1 and back, every two seconds, for a mark that pulses while a thread works.
f32 agent_pulse(App *app);
// `ms`, or less while a thread works, so that the loop wakes for the next step of its marks.
u32 agent_wait_ms(App *app, u32 ms);
void agent_panel_draw(App *app, RectF area);
void agent_panel_click(App *app, const Event *ev);
bool agent_panel_hover(App *app, f32 x, f32 y);
// A drag that selects text of the conversation or moves a thread's tab along the strip;
// false when none is under way.
bool agent_panel_drag(App *app, f32 x, f32 y);
void agent_panel_release(App *app);
// Adds a text file to what the next message carries. False (and the status
// bar says why) for a folder, a file that is not text, or one too large.
bool agent_add_file(App *app, const char *path);
// Adds a picture copied to the clipboard (PNG, JPEG, GIF or WebP bytes) to what the next
// message carries, keeping it as a file so the conversation can draw it. False (and the
// status bar says why) when the agent takes no pictures, or it is not one.
bool agent_paste_image(App *app, Str bytes);
// The model settings of the agent, for others who ask a model (the review's guide).
typedef struct AiConfig AiConfig;
const AiConfig *agent_config(App *app);
// Remembers that `text` was just copied from the selection of a tab, so that pasting it in
// the agent's field can name its file and lines. Anything else copied forgets it.
void agent_note_copy(App *app, Tab *t, Str text);
// Pasting `text` in the agent's field: true when it was lines copied from a file, which then
// go with the next message as an attachment instead of as text.
bool agent_paste_reference(App *app, Str text);
// Text that goes with the next message of the agent panel, under a name; shows the panel.
void agent_attach_text(App *app, Str name, Str block);
void agent_drop_hover(App *app, bool over);
void agent_panel_scroll(App *app, f64 dy);
void agent_panel_context(App *app, const Event *ev);
// The find bar on the conversation of the thread shown (workspace.c opens it there with
// app_find_in_agent). agent_find looks for `query`, with the FIND_ flags of text/search.h, in
// what the conversation shows; the newest match is chosen and shown with `jump`, and otherwise
// the one that was, or the next after it. An empty query drops the matches. *error (may be
// NULL) says why a regular expression is not one.
void agent_find(App *app, Str query, u32 flags, bool jump, const char **error);
// Chooses the next match down (or up, backward), wrapping around, and scrolls to it. False
// when there are no matches.
bool agent_find_step(App *app, bool backward);
u32 agent_find_count(App *app);
i32 agent_find_current(App *app); // -1 when none is chosen
// Where the bar stands in the panel, above the conversation.
RectF agent_find_area(App *app);
// What is selected of the conversation, as it would be copied; empty for nothing.
Str agent_selected_text(App *app, Arena *arena);
// The list of a search of every thread: its results for what is typed (the picker asks), and
// the list closed.
void agent_search_threads(App *app, Str query);
void agent_search_closed(App *app);
Editor *agent_editor(App *app);
bool agent_enabled(App *app, const char *action);
// A control of the panel as drawn in the last frame, by name ("stop", "send", "follow"), for tests.
bool agent_target(App *app, Str name, RectF *out);
// The queries "agent.*" of app_query (documentation/testing.md lists them).
bool agent_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error);
// Threads by their id, for the control socket (control.c). The state is a ThreadState
// (ai/thread_file.h), -1 for no such thread.
Str agent_threads_json(App *app, Arena *arena);
bool agent_thread_new(App *app, Str agent, Str worktree, Str prompt, char *id_out, Arena *arena,
                      Str *error);
bool agent_thread_send(App *app, Str id, Str text, Arena *arena, Str *error);
// The same, with what the transcript shows of the message (empty: all of it).
bool agent_thread_send_shown(App *app, Str id, Str text, Str shown, Arena *arena, Str *error);
// For review_agent.c. The open thread about the review with this base (the last one opened),
// without showing it; false when there is none.
bool agent_find_review_thread(App *app, const char *spec, char *id_out);
// That thread, made when there is none and `create` (a thread that only reads, in plan mode),
// shown in the panel. id_out holds 40 bytes.
bool agent_review_thread(App *app, const char *spec, bool create, char *id_out);
// What a thread shows, and whether a turn is under way; NULL for no such thread.
const struct Transcript *agent_thread_transcript(App *app, Str id, bool *working);
// The thread's record of what became of its proposals, to read and change in place; kept with
// the thread. NULL for no such thread.
char *agent_thread_proposals(App *app, Str id, usize *cap);
// Shows the panel with the keyboard in its field.
void agent_focus_field(App *app);
int agent_thread_state(App *app, Str id);
// Brings the thread to the front of the agent panel, with the keyboard; false for no such
// thread.
bool agent_thread_show(App *app, Str id);
bool agent_thread_text(App *app, Str id, bool whole, Arena *arena, Str *out);
bool agent_thread_diff(App *app, Str id, Arena *arena, Str *out);
bool agent_thread_stop(App *app, Str id);
bool agent_thread_answer(App *app, Str id, bool allow, Arena *arena, Str *error);
bool agent_thread_set_mode(App *app, Str id, Str mode, Arena *arena, Str *error);
enum {
    AGENT_PANEL,
    AGENT_NEW_THREAD,
    AGENT_CLOSE_THREAD,
    AGENT_NEXT_THREAD,
    AGENT_MOVE_THREAD_LEFT,
    AGENT_MOVE_THREAD_RIGHT,
    AGENT_RENAME_THREAD,
    AGENT_THREADS,
    AGENT_NEW_WORKTREE_THREAD,
    AGENT_OPEN_WORKTREE,
    AGENT_REVIEW_WORKTREE,
    AGENT_TAKE_WORK,
    AGENT_PERMISSION_MODE,
    AGENT_TOGGLE_PLAN_MODE,
    AGENT_TRUST_FOLDER,
    AGENT_NEXT_ATTENTION,
    AGENT_DELETE_THREAD,
    AGENT_SEND,
    AGENT_STOP,
    AGENT_QUEUE_SEND_NOW,
    AGENT_QUEUE_EDIT,
    AGENT_QUEUE_REMOVE,
    AGENT_QUEUE_CLEAR,
    AGENT_COPY,
    AGENT_COPY_MESSAGE,
    AGENT_COPY_CODE,
    AGENT_OPEN_IMAGE,
    AGENT_COPY_THREAD,
    AGENT_COMPACT_THREAD,
    AGENT_EDIT_MESSAGE,
    AGENT_EDIT_CANCEL,
    AGENT_ADD_SELECTION,
    AGENT_REVIEW,
    AGENT_ACCEPT_HUNK,
    AGENT_REJECT_HUNK,
    AGENT_ACCEPT_ALL,
    AGENT_REJECT_ALL,
    AGENT_ACCEPT_COMPLETION,
    AGENT_TOGGLE_COMPLETIONS,
    AGENT_DISMISS_COMPLETION,
    AGENT_CHOOSE,
    AGENT_REMOVE_ATTACHMENT,
    AGENT_PASTE_TEXT,
    AGENT_OPEN_ATTACHMENT,
    AGENT_SIGN_IN,
    AGENT_OPTIONS,
    AGENT_UNDO_CHANGE,
    AGENT_FOLLOW,
    AGENT_PLAN_PROCEED,
    AGENT_PLAN_PROCEED_IN_THREADS,
    AGENT_PLAN_REVISE,
    AGENT_PLAN_COMMENT,
    AGENT_PLAN_OPEN,
    AGENT_FIND,
    AGENT_PIN_MESSAGE,
    AGENT_PINNED_MESSAGES,
    AGENT_SEARCH_THREADS,
};
void act_agent(App *app, int what, int b);

// control.c: the control socket and `wye ctl`.
void control_init(App *app);
void control_shutdown(App *app);
void control_tick(App *app);
// Where the window's control socket is; NULL when it has none.
const char *control_socket(App *app);
// `ms`, or less when a wait of a client times out sooner.
u32 control_wait_ms(App *app, u32 ms);
// `wye ctl ...`: argv after "ctl". Returns the process's exit status.
int control_main(int argc, char **argv);

// predict.c: edit predictions.
void predict_init(App *app);
void predict_shutdown(App *app);
// From the person's own settings ("edit_predictions"); a project cannot turn them on.
void predict_configure(App *app, const JsonValue *settings);
void predict_tick(App *app);
// How long the loop may sleep: `ms`, or less when a request is due sooner.
u32 predict_wait_ms(App *app, u32 ms);
// The modifiers held, for the mode that shows predictions only while Alt is down.
void predict_mods(App *app, u32 mods);
// Turned on: the model provider's inline completions then stay out of the way.
bool predict_enabled(App *app);
// A change is on screen: the keys of the "prediction" context are its.
bool predict_visible(App *app);
// Whether a key bound to `action` in that context is taken, or goes on to the editor.
bool predict_key_applies(App *app, const char *action, u32 mods);
// The next edits of a document are not the person typing (a reload, a formatter).
void predict_not_typing(App *app, OpenDoc *od);
// Over the text of a tab: the box of a change, or the hint at the edge.
void predict_draw(App *app, Tab *t);
// How the change on screen is shown, for tests: "none", "box", "ghost" for text on one
// line, or "ghost, N lines below" ("above") for whole lines.
Str predict_look(App *app, Arena *arena);
// The status bar's segment, full or short; empty when off. tone: 0 plain, 1 dim, 2 bad.
const char *predict_status_text(App *app, bool narrow, int *tone);
enum {
    PREDICT_ACCEPT,
    PREDICT_ACCEPT_WORD,
    PREDICT_ACCEPT_LINE,
    PREDICT_DISMISS,
    PREDICT_SHOW,
    PREDICT_TOGGLE,
    PREDICT_STATS,
    PREDICT_MODEL,
    PREDICT_RESTART,
    PREDICT_DELETE_MODELS,
    PREDICT_MENU,
};
void act_predict(App *app, int what, int b);

// mic.c: the microphone, shared. Voice input and a recording each open it and each read every
// sample (16-bit mono at VOICE_RATE); the first to open it chooses the device. With a script's
// audio set (voice-audio), that plays instead and no device is opened.
enum { MIC_VOICE, MIC_RECORD, MIC_USERS };
void mic_init(App *app);
void mic_shutdown(App *app);
bool mic_open(App *app, u32 user, const char *device, bool *fell_back, char *error, usize cap);
void mic_close(App *app, u32 user);
bool mic_is_open(App *app, u32 user);
// The window closes: a microphone opened on it is let go (its users hear nothing more).
void mic_window_closing(App *app, Window *window);
usize mic_read(App *app, u32 user, i16 *out, usize cap);
// Takes the samples over (malloc'd).
void mic_set_script(App *app, i16 *samples, usize count);

// record.c: screen recording.
void record_init(App *app);
// Ends a recording that runs, and waits for its file.
void record_shutdown(App *app);
void record_tick(App *app);
// `ms`, or less while recording: the elapsed time shown, a frame owed, the microphone.
u32 record_wait_ms(App *app, u32 ms);
// After a frame is drawn and before it is shown: takes it when a recording wants it.
void record_frame(App *app);
// Over everything else: the outline of a recorded tab, and the controls when there is no status
// bar to hold them.
void record_draw(App *app);
bool record_mouse_down(App *app, f32 x, f32 y);
// The floating controls of the last frame, for tests: "mark", "pause" or "stop"; empty when
// they are not shown.
RectF record_control_rect(App *app, Str which);
// What the status bar shows: false when nothing is recorded. *paused, the elapsed time as text,
// and whether the red mark is lit (it blinks once a second).
bool record_status(App *app, bool *paused, char *elapsed, usize cap, bool *lit);
bool record_enabled(App *app, const char *action);
// A recording was stopped and its file is not written yet.
bool record_finishing(App *app);
// A recording runs, or is paused.
bool record_active(App *app);
// The window is closing: a recording of it stops and is written.
void record_window_closing(App *app, AppWindow *w);
// For application tests: "idle", "recording window 640x400 frames 3"...; the last file.
Str record_state_text(App *app, Arena *arena);
Str record_last_file(App *app, Arena *arena);
// For scripts: "state ...\nfile PATH\nframes N\ndropped N\nerror ...\n", the file in full.
Str record_script_text(App *app, Arena *arena);
enum { RECORD_WINDOW, RECORD_TAB, RECORD_PAUSE, RECORD_STOP, RECORD_MENU, RECORD_REVEAL };
void act_record(App *app, int what, int b);

// voice.c: voice input.
void voice_init(App *app);
void voice_shutdown(App *app);
// From the person's own settings ("voice"); a project cannot turn it on.
void voice_configure(App *app, const JsonValue *settings);
void voice_tick(App *app);
// `ms`, or less while recording, so that the loop wakes to take the microphone's samples.
u32 voice_wait_ms(App *app, u32 ms);
// Recording: the keys of the "voice" context are its.
bool voice_listening(App *app);
// Around a key press: which key started a recording, for push-to-talk. voice_key_down returns
// true when the key is the held shortcut repeating, which then goes nowhere else.
bool voice_key_down(App *app, u32 key, bool repeat);
void voice_key_dispatched(App *app);
void voice_key_up(App *app, u32 key);
// The status bar's segment; empty when voice input is off, and when it waits for the person,
// which `ready` says (the bar shows a microphone). tone: 0 plain, 1 dim, 2 bad.
const char *voice_status_text(App *app, int *tone, bool *ready);
// Scripts: a WAV file played instead of the microphone; the state, as text.
bool voice_set_script_audio(App *app, const char *path);
Str voice_state_text(App *app, Arena *arena);
bool voice_action_enabled(App *app, const char *action);
enum {
    VOICE_DICTATE,
    VOICE_COMMAND,
    VOICE_STOP,
    VOICE_CANCEL,
    VOICE_RESTART,
    VOICE_DELETE_MODELS,
    VOICE_MENU,
    VOICE_MICROPHONE,
    VOICE_LANGUAGE,
};
// The language voice input transcribes: "auto" or a code such as "it".
const char *voice_language(App *app);
// The Whisper model for that language: its own from "models", else "model".
const char *voice_model(App *app);
// The recording device voice input uses: a name, or "" for the system's default.
const char *voice_microphone(App *app);
void act_voice(App *app, int what, int b);
// A completion is shown as ghost text: Tab and Escape are its keys.
bool agent_ghost_shown(App *app);
// The completion shown as ghost text, from where it was offered; "" when none is.
const char *agent_ghost_text(App *app);
// Whether the external agent of the thread shown is still opening its session: it ends by
// itself, ready or failed, and a test waits for it.
bool agent_starting(App *app);
// An MCP server of the settings is starting (or renewing its token).
bool agent_mcp_starting(App *app);
// Whether the external agent of the thread shown was asked for another model or option and
// has not answered: it answers by itself, and a test waits for it.
bool agent_changing(App *app);
// Something else set the inlays of a view; the ghost text is put back.
void agent_inlays_replaced(App *app, Tab *t);

// agent.c: how long the lines an agent wrote stay tinted (ai.change_highlight_ms), and at most.
#define AGENT_TINT_MS 2000
#define AGENT_TINT_MAX_MS 60000
// ai.max_delegates: the delegated threads one thread may have at work at once.
#define AGENT_DELEGATES 4
#define AGENT_DELEGATES_MAX 8

#endif
