// ai/acp: an external agent, a program that speaks the Agent Client Protocol
// (JSON-RPC over its stdin and stdout). It does its own thinking and brings
// its own tools; Wye shows what it says, lends it the files of the project,
// and turns what it writes into proposed changes. In a folder the person
// trusted it also lends terminals: commands run as run_command's do
// (ai/tools.h), in the sandbox, after the person's yes in ask mode, never in
// plan mode. Headless.
#ifndef WYE_AI_ACP_H
#define WYE_AI_ACP_H

#include "ai/agent.h"

#define ACP_MAX_OPTIONS 8
#define ACP_MAX_TERMINALS 16 // commands of one agent alive at once
#define ACP_MAX_AUTH 8       // ways of signing in an agent offers

typedef enum AcpState {
    ACP_STARTING, // the program is being started and a session opened
    ACP_READY,
    ACP_WORKING, // a prompt is being answered
    ACP_FAILED,
} AcpState;

// The agent asks before doing something; `request` goes back with the answer.
typedef struct AcpQuestion {
    u64 request; // 0: nothing is being asked
    char title[200];
    u32 count;
    struct {
        char id[64], name[80], kind[24];
    } options[ACP_MAX_OPTIONS];
    // Wye's own question about a command: the allow rule its option "wye-always" adds, which
    // the app keeps for the project before it answers; "" when there is none.
    char rule[CMDRULE_MAX_LEN + 1];
} AcpQuestion;

#define ACP_MAX_MODELS 48

// The models an agent offers, when it offers a choice.
typedef struct AcpModels {
    u32 count;
    i32 current; // index of the one in use; -1 when unknown
    struct {
        char value[96], name[96], description[120];
    } items[ACP_MAX_MODELS];
} AcpModels;

// Another choice the agent offers beside the model: a mode, an effort...
typedef struct AcpOption {
    char id[64], name[64], category[32];
    AcpModels choices;
} AcpOption;

typedef struct AcpAgent AcpAgent;

// env gives the project folder and the files; it outlives the agent. Never
// NULL: a program that cannot be started is an agent that has failed.
AcpAgent *acp_start(const char *name, char *const argv[], char *const env_vars[],
                    const ToolEnv *env, const char *log, void (*wake)(void *user), void *user);
void acp_stop(AcpAgent *a);
// Before the first poll, for a thread kept from an earlier run: when the agent says it can
// load sessions and `session` is not empty, it is asked to load that one and tells the
// conversation again itself. Otherwise, or when the loading fails, `history` is shown as it
// was, a note says the agent does not remember it, and a new session is opened. `history` and
// `queue` are taken over and left empty; what waits in the queue stays held.
void acp_restore(AcpAgent *a, const char *session, Transcript *history, MessageQueue *queue);
// The session the agent opened (or loaded); empty until then.
const char *acp_session(const AcpAgent *a);
// Main thread: reads what arrived, answers the agent's requests.
void acp_poll(AcpAgent *a);
AcpState acp_state(const AcpAgent *a);
const char *acp_error(const AcpAgent *a);
Transcript *acp_transcript(AcpAgent *a);
// Sends what the person says; held back until the session is open. While a
// prompt is being answered the message waits in the queue and goes when the
// turn ends. False when it is empty, the agent failed or the queue is full.
bool acp_prompt(AcpAgent *a, Str text, Str shown);
// A file that goes with a prompt: its type ("image/png"), its bytes in base64 and its name.
typedef AiFile AcpFile;
// The same, with files before the text. False also when the agent said it does not take one of
// them (acp_takes_file).
bool acp_prompt_with(AcpAgent *a, Str text, Str shown, const AcpFile *files, u32 count);
// The messages waiting, as ai_agent_queue.
MessageQueue *acp_queue(AcpAgent *a);
// Sends the first message waiting, when no prompt is being answered.
bool acp_resume(AcpAgent *a);
// Asks the agent to stop the turn under way, if any, and sends this message
// as soon as it has; the others wait behind it in their order.
bool acp_send_now(AcpAgent *a, u32 index);
// Whether the agent said it takes images; true until it has said (its answer comes first).
bool acp_takes_images(const AcpAgent *a);
// Whether the agent takes a file of this type: an image when it takes images, a sound when it
// takes audio, and anything as a resource embedded in the prompt when it takes those
// ("embeddedContext"). True until it has said.
bool acp_takes_file(const AcpAgent *a, const char *mime);
// Asks the agent to stop the turn under way.
void acp_cancel(AcpAgent *a);
// What the agent is waiting to be told, if anything.
const AcpQuestion *acp_question(const AcpAgent *a);
// The chosen option of the question, or NULL to refuse by cancelling.
void acp_answer(AcpAgent *a, const char *option_id);
// Signing in. An agent that keeps an account of its own (a subscription, a key it stores) says
// in its first answer how one signs in to it, and refuses a session or a message with the
// protocol's "authentication required" when nobody is signed in or the sign-in has expired.
// The ways it offers are then asked of the person as a question (acp_question), whose answer
// is one of them. A way is either the agent's own to carry out, on an "authenticate" request,
// or a command to run in a terminal, where the person types what it asks: that one the
// application runs.
//
// Whether the agent refused for want of a sign-in and none has been made since.
bool acp_needs_auth(const AcpAgent *a);
// Whether a sign-in is under way: a way was chosen and has not ended. While none is, an agent
// that needs one only waits for the person.
bool acp_auth_busy(const AcpAgent *a);
// How many ways of signing in the agent offers.
u32 acp_auth_count(const AcpAgent *a);
// Asks the person how to sign in, whether or not the agent refused: to sign in again, or to
// another account. False when the agent offers no way, failed, or something else is asked.
bool acp_ask_auth(AcpAgent *a);
// The command line of a way of signing in as the agent describes it, for a shell: the
// command and the arguments of its "_meta": {"terminal-auth": {"command", "args"}}, each
// word in single quotes so that it reaches the program as it is. Empty when the way has no
// command, or one that is not plain text (a control character, a word of 4096 bytes or
// more, more than 64 arguments, an argument that is not a string).
Str acp_login_line(Arena *arena, const JsonValue *method);
// The sign-in the person chose, when it is a command for a terminal and has not been taken
// yet: its command line for a shell, every word quoted, and the name to show. Taken once.
bool acp_login_take(AcpAgent *a, Arena *arena, Str *command, Str *label);
// The command of acp_login_take ended, with success or not: the session that was refused is
// opened, or the person is asked again.
void acp_login_done(AcpAgent *a, bool ok);
// What the agent offers to choose from; count is 0 while it offers nothing.
const AcpModels *acp_models(const AcpAgent *a);
// Asks the agent to use another of its models, by value. False when it
// offers no choice or that is not one of them.
bool acp_set_model(AcpAgent *a, const char *value);
// Whether a change of the model or of an option was asked of the agent and it has not
// answered yet: what acp_models and acp_options say is still the old value.
bool acp_changing(const AcpAgent *a);
// The agent's other choices, in its order; *count is 0 while it offers none.
const AcpOption *acp_options(const AcpAgent *a, u32 *count);
// Asks the agent to change one, by ids. False when it is not one it offers.
bool acp_set_option(AcpAgent *a, const char *id, const char *value);
// Tokens and cost as the agent reports them, and the speed of its answers
// (always estimated: agents do not say how many tokens they wrote).
void acp_stats(const AcpAgent *a, AiUsage *out);

// What a block of the protocol's content shows as in the panel, in Markdown:
// text as it is, a link to a resource as a link, an embedded resource as its
// text in a fence, audio as its type. An image's bytes are written once to a
// file under `image_dir`, named after them, and shown from there; with no
// folder, or bytes that are not a picture, it is "[image]". Empty for a block
// that is not one of these.
Str acp_block_markdown(Arena *arena, const JsonValue *block, const char *image_dir);
// What shows under a tool call's line, from its "content": what it produced,
// cut after a few lines, and each change of a file as a ```diff block.
Str acp_tool_markdown(Arena *arena, const JsonValue *content, const char *image_dir);
// Where a tool call's "locations" say the agent is working: the path of the last one that
// names a file, as the agent wrote it, and its line counted from 1 (0 when it gives none, or
// one that is no line number). False when no location names a file.
bool acp_tool_location(const JsonValue *locations, Str *path, u32 *line);
// The path of the last "diff" of a tool call's content: a file it changes.
bool acp_tool_diff_path(const JsonValue *content, Str *path);
// What a tool call of this "kind" does at the files of its locations: "read" reads them,
// "edit", "delete" and "move" change them, "execute" runs a command (in the folder its command
// names: cmdrules_folder), anything else only works there.
ToolVisit acp_tool_visit(Str kind);

#endif
