// ai/agent: the built-in agent. A conversation with a model that may ask for
// tools; their results go back to it until it has nothing more to ask.
// Headless: the tools reach the project through a ToolEnv, so the whole loop
// runs in tests against a scripted model.
#ifndef WYE_AI_AGENT_H
#define WYE_AI_AGENT_H

#include "ai/mcp.h"
#include "ai/provider.h"
#include "ai/tools.h"

#define AGENT_MAX_STEPS 60 // requests for one message of the person

// What a person reads of a conversation, whoever the agent is.
typedef enum NoteKind {
    NOTE_USER,
    NOTE_ASSISTANT,
    NOTE_THOUGHT, // an external agent thinking aloud
    NOTE_TOOL,    // one line per call
    NOTE_ERROR,
    NOTE_INFO,
} NoteKind;

typedef enum NoteStatus { NOTE_PLAIN, NOTE_RUNNING, NOTE_DONE, NOTE_FAILED } NoteStatus;

typedef struct Note {
    NoteKind kind;
    NoteStatus status;
    ByteBuf text;
    char id[80]; // of a tool call
} Note;

typedef struct Transcript {
    Array(Note) notes;
    u64 revision; // changes with every change
} Transcript;

Note *transcript_add(Transcript *t, NoteKind kind, Str text);
// Continues the last note when it is of this kind, or starts one.
void transcript_append(Transcript *t, NoteKind kind, Str text);
Note *transcript_find(Transcript *t, Str id);
void transcript_clear(Transcript *t);

// What a thread has used, for the panel. Counts are 0 when nobody said.
typedef struct AiUsage {
    u64 input, output;           // tokens, the whole thread
    u64 cache_read, cache_write; // of the input
    u64 context;                 // tokens of the conversation the model last read
    u64 window;                  // the most it can read, when known
    f64 cost;                    // what it cost so far, when the agent says
    char currency[8];
    f64 rate;       // output tokens a second, of the answer streaming or the last one
    bool estimated; // the rate is guessed from the length of the text
    bool output_estimated; // so is the output count
    bool streaming;
} AiUsage;

typedef struct AiAgent AiAgent;

// config and env belong to the caller and outlive the agent.
AiAgent *ai_agent_new(const AiConfig *config, const ToolEnv *env, void (*wake)(void *user),
                      void *user);
void ai_agent_free(AiAgent *a);
// Servers whose tools are offered too, under "<server>__<tool>". Not owned.
void ai_agent_set_mcp(AiAgent *a, McpServer **servers, u32 count);
// What the person says next; `shown` is what the transcript keeps of it (empty:
// all of it). Ignored while the agent is busy.
bool ai_agent_send(AiAgent *a, Str text, Str shown);
// The same, with images before the text: type ("image/png") and base64 bytes.
// Anthropic only: other providers get no images, and false is returned.
typedef struct AiImage {
    const char *mime;
    Str data;
} AiImage;
bool ai_agent_send_with(AiAgent *a, Str text, Str shown, const AiImage *images, u32 count);
// Main thread, whenever woken and while ai_agent_busy.
void ai_agent_poll(AiAgent *a);
// Gives up the request and the tools under way.
void ai_agent_stop(AiAgent *a);
bool ai_agent_busy(const AiAgent *a);
// Waiting to try again: poll again soon even if nothing wakes.
bool ai_agent_waiting(const AiAgent *a);
Transcript *ai_agent_transcript(AiAgent *a);
const AiConversation *ai_agent_conversation(const AiAgent *a);
void ai_agent_usage(const AiAgent *a, u64 *input_tokens, u64 *output_tokens);
void ai_agent_stats(const AiAgent *a, AiUsage *out);

#endif
