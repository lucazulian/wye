// ai/agent: the built-in agent. A conversation with a model that may ask for
// tools; their results go back to it until it has nothing more to ask.
// Headless: the tools reach the project through a ToolEnv, so the whole loop
// runs in tests against a scripted model.
#ifndef WYE_AI_AGENT_H
#define WYE_AI_AGENT_H

#include "ai/mcp.h"
#include "ai/mcp_apps.h"
#include "ai/provider.h"
#include "ai/tools.h"

#include <time.h>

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
    ByteBuf detail; // Markdown shown under a tool call's line: its output, its diffs
    char id[80];    // of a tool call
    u8 visit;       // what an external agent's tool call does at its files: a ToolVisit
    // Milliseconds since 1970: when the note began, and when it last changed (its text grew, a
    // call ended). 0 when not known, as in a thread kept by a version that did not say.
    i64 at, until;
    bool pinned; // the person marked it to find it again: only a message can be (note_is_message)
} Note;

void note_free(Note *n);
// The note changed now: its `until` moves.
void note_touch(Note *n);

typedef struct Transcript {
    Array(Note) notes;
    u64 revision; // changes with every change
} Transcript;

Note *transcript_add(Transcript *t, NoteKind kind, Str text);
// Continues the last note when it is of this kind, or starts one.
void transcript_append(Transcript *t, NoteKind kind, Str text);
Note *transcript_find(Transcript *t, Str id);
// A setting of the agent the person changed (`what`: "model", "mode", "opt:ID"), marked where
// it happened as a NOTE_INFO saying `text`. The note keeps the value from `before`, to go back
// to. While nothing is said after it, another change of the same setting rewrites the mark
// instead of adding one, and going back to the first value removes it. Nothing is marked in
// a conversation that has not begun, or when `before` and `now` are the same.
void transcript_change(Transcript *t, const char *what, Str before, Str now, Str text);
bool note_is_change(const Note *n);
// Whether a note is something that was said: a message of the person's or an answer of the
// agent's. These are what can be pinned, and what the threads are searched in.
bool note_is_message(const Note *n);
// Pins note i, or takes its pin away. False, and nothing changed, when it is no message.
bool transcript_pin(Transcript *t, usize i, bool on);
// The change the last note marks, which can still be taken back; false when there is none.
// `what` and `before` point into the note.
bool transcript_last_change(const Transcript *t, Str *what, Str *before);
// Removes note i, keeping the order of the others.
void transcript_remove(Transcript *t, usize i);
void transcript_clear(Transcript *t);
// About how many bytes the transcript holds: its notes, their text and details.
usize transcript_memory(const Transcript *t);
// The turn that the person's message at note `user` began: when it was sent, and when the
// agent last said or did something before the person's next message. Marks of a changed
// setting are no part of a turn. False when the note is not a message of the person's, or it
// or nothing after it has a time.
bool transcript_turn(const Transcript *t, usize user, i64 *start, i64 *end);
// An external agent that loads a session tells the conversation again, and the notes it
// makes then are as old as the telling and know nothing of what the person did with them:
// each one that matches the note at the same place of `kept` (same kind, same text) takes
// that one's times and its pin, the others have neither.
void transcript_take_kept(Transcript *to, const Transcript *kept);

// How the panel says when. A day, both dates local: "Today", "Yesterday", "Monday 14
// December", with the year when it is not today's.
void when_day(const struct tm *day, const struct tm *today, char *out, usize cap);
// A length of time: "0.4 s", "41 s", "3 min", "2 h 5 min", "3 days".
void when_length(i64 ms, char *out, usize cap);

// A place in a transcript: a note, and a byte offset in its text.
typedef struct TranscriptPoint {
    u32 note, offset;
} TranscriptPoint;

// The text between two places, in either order, as the panel shows it: notes
// apart by a blank line, tool lines by a line break, no trailing blanks. A place
// past the end is taken as the end: an answer may have been taken back since.
Str transcript_text(const Transcript *t, Arena *arena, TranscriptPoint from, TranscriptPoint to);
// The whole conversation as Markdown: the person's messages and the agent's
// under headings of their own, tool calls as a list, thoughts as quotes.
Str transcript_markdown(const Transcript *t, Arena *arena);

// What a thread has used, for the panel. Counts are 0 when nobody said.
typedef struct AiUsage {
    u64 input, output;           // tokens, the whole thread
    u64 cache_read, cache_write; // of the input
    u64 context;                 // tokens of the conversation the model last read
    u64 window;                  // the most it can read, when known
    f64 cost;                    // what it cost so far, when the agent says
    char currency[8];
    f64 rate;              // output tokens a second, of the answer streaming or the last one
    bool estimated;        // the rate is guessed from the length of the text
    bool output_estimated; // so is the output count
    bool streaming;
} AiUsage;

typedef struct AiAgent AiAgent;

// config and env belong to the caller and outlive the agent.
AiAgent *ai_agent_new(const AiConfig *config, const ToolEnv *env, void (*wake)(void *user),
                      void *user);
void ai_agent_free(AiAgent *a);
// Servers whose tools are offered too, under "<server>__<tool>". Not owned. A tool whose
// permission is "deny", or that only an app's view may call, is not offered; in plan mode only
// those that say they change nothing are. A call to a tool whose permission is "ask" waits for
// the person's yes (ai_agent_question).
//
// When the servers' tools are many (AiConfig.mcp_tool_loading), their schemas are not sent
// with every request: the model is offered load_mcp_tools instead, which names every tool with
// the first line of its description, and a tool it loads is offered whole from then on.
void ai_agent_set_mcp(AiAgent *a, McpServer **servers, u32 count);
// Where the views of MCP Apps open (ai/mcp_apps.h); NULL: none do. Not owned. A call to a
// tool that has a view opens it, and its note links to its page; what the view asks the
// thread (a message, context for the model) comes back here.
void ai_agent_set_mcp_apps(AiAgent *a, McpAppHost *apps);
// Sends what the thread's views asked to say, as the person's messages (queued as theirs are).
void ai_agent_app_messages(AiAgent *a);
// The name of the tool that loads the others.
#define AI_LOAD_MCP_TOOLS "load_mcp_tools"
// Whether the servers' tools are offered on demand now, and how many of them are loaded.
bool ai_agent_mcp_lazy(const AiAgent *a, u32 *loaded);
// What the person says next; `shown` is what the transcript keeps of it (empty:
// all of it). While the agent is busy the message waits in the queue (see
// below) and goes when the turn ends. False when it is empty or the queue is full.
bool ai_agent_send(AiAgent *a, Str text, Str shown);
// A file that goes with a message as itself, not as text: its type ("image/png",
// "application/pdf"), its bytes in base64, and its name (a path, or what it is shown as; may be
// NULL), which a document is titled with and an external agent is given as its address.
typedef struct AiFile {
    const char *mime;
    Str data;
    const char *name;
} AiFile;
// The type of a file, from its first bytes, else from its name's extension: one of the strings
// of a fixed table, "application/octet-stream" when neither says. Never NULL.
const char *ai_file_mime(Str name, Str bytes);
// The same string of the table for a type written elsewhere ("image/png" read back), or
// "application/octet-stream" for a type it does not have.
const char *ai_mime_known(Str mime);
bool ai_mime_is_image(const char *mime); // PNG, JPEG, GIF or WebP: what models are shown
// Whether a model of this provider takes such a file: Anthropic's take images and PDF
// documents, Gemini's the same but GIF pictures; the chat completions of local servers take none.
bool ai_provider_takes(AiProvider p, const char *mime);
// The same, with files before the text. False, and nothing sent, when the provider does not
// take one of them (ai_provider_takes).
bool ai_agent_send_with(AiAgent *a, Str text, Str shown, const AiFile *files, u32 count);

#define QUEUE_MAX 32 // messages waiting in one thread

// A message written while the agent was at work. It joins the conversation,
// and the transcript, only when its turn comes. Everything in it is owned.
typedef struct Queued {
    Str text, shown; // shown is never empty unless the message is files alone
    AiFile *files;
    u32 file_count;
} Queued;

// The messages waiting, the first to go first, whoever the agent is. One goes
// each time a turn ends well. After a turn that failed or was stopped the queue
// is held: nothing goes until the person sends or resumes.
typedef struct MessageQueue {
    Array(Queued) items;
    bool held;
    u64 revision; // changes with every change
} MessageQueue;

// Copies the message in at the end. False when the queue is full.
bool queue_push(MessageQueue *q, Str text, Str shown, const AiFile *files, u32 count);
// Takes the first one out; the caller frees it with queued_free.
bool queue_pop(MessageQueue *q, Queued *out);
void queued_free(Queued *m);
bool queue_remove(MessageQueue *q, u32 index);
// Puts one in front of the others, which keep their order.
bool queue_move_first(MessageQueue *q, u32 index);
void queue_clear(MessageQueue *q);
void queue_hold(MessageQueue *q, bool held);

// The agent's queue. Messages are taken out of it with queue_remove and
// queue_clear; they go in through ai_agent_send alone.
MessageQueue *ai_agent_queue(AiAgent *a);
// A conversation from before (a thread kept on disk): what the model is sent, what the
// transcript shows and the messages waiting, all taken over and left empty. Only while
// nothing is under way. What waits stays held until the person sends or resumes.
void ai_agent_restore(AiAgent *a, AiConversation *conversation, Transcript *transcript,
                      MessageQueue *queue);
// Sends the first message waiting, when the agent is idle and the queue held.
bool ai_agent_resume(AiAgent *a);
// Gives up the turn under way, if any, and sends this message at once; the
// others wait behind it in their order.
bool ai_agent_send_now(AiAgent *a, u32 index);
// What the person sent as note `note` of the transcript, all of it (attached
// text included), to be edited and sent again. False when that note is not a
// message of theirs, or it carried files.
bool ai_agent_sent_text(const AiAgent *a, u32 note, Arena *arena, Str *out);
// Sends this message in place of the person's at `note`: the turn under way
// is given up, and that message and everything after it leave the transcript
// and the conversation. The messages waiting stay, behind this one. False, and
// nothing changes, when the note is not a message of the person's or the
// message could not be sent (empty, files the provider does not take, the
// queue full).
bool ai_agent_resend(AiAgent *a, u32 note, Str text, Str shown, const AiFile *files, u32 count);
// Compaction. A long conversation does not fit what the model can read, so the model is asked
// to write a summary of it, and from then on it is sent the summary and what was said since.
// Nothing is lost on the person's side: the transcript keeps every note, and the conversation
// every message (ai_conversation_view says what is sent), so that a message from before can
// still be edited and sent again, which drops the summary. What the summary leaves out, the
// model no longer knows: files that came with messages are among it.
//
// It happens by itself before a request, when the conversation the model last read filled its
// window (ai_context_window) past AiConfig.compact_at percent: in the middle of a turn too,
// which then goes on. The transcript shows it as a line (AI_COMPACT_LINE) with the summary
// under it. A summary that does not come (an error, a refusal, one cut short) is said as an
// error, and the turn ends there.
#define AI_COMPACT_LINE "Compact the conversation"
// Whether ai_agent_compact would do something: the agent idle, and messages no summary
// stands for yet.
bool ai_agent_can_compact(const AiAgent *a);
// Compacts now, whatever the size. False, and nothing done, when it cannot.
bool ai_agent_compact(AiAgent *a);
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
// The rules file (ai/rules.h) the last request quoted in its system prompt; "" for none.
const char *ai_agent_rules(const AiAgent *a);

// What a question asks about.
typedef enum AiQuestionKind {
    AI_ASK_COMMAND, // run_command in ask mode (ai/tools.h)
    AI_ASK_MCP,     // a tool of an MCP server whose permission is "ask"
    AI_ASK_IMAGE,   // generate_image in ask mode
    AI_ASK_SITE,    // a web tool at a site no rule names, in any mode (ai/web.h)
    // What the browser asks every time, in any mode; `site` is the page's site.
    AI_ASK_SCRIPT,   // browser_evaluate, the first time on a site: `command` is the script
    AI_ASK_UPLOAD,   // browser_upload: `command` is the file's path
    AI_ASK_DOWNLOAD, // a page wants to save a file: `command` is its name
} AiQuestionKind;

// A question a call under way asks (the web's), not one a call waits on before it starts.
bool ai_question_of_a_call(u8 kind);

// A call that waits for the person's yes.
typedef struct AiQuestion {
    u64 request; // 0: nothing is asked
    u8 kind;     // AiQuestionKind
    char title[240];
    char command[1024]; // what would run, the tool's arguments, or the image's description;
                        // cut when long
    bool unconfined;    // it would run without the sandbox
    char server[64];    // AI_ASK_MCP: the server, and the tool by its own name
    char tool[129];
    char site[300]; // AI_ASK_SITE: the site, as a rule for it would be written; `command`
                    // holds the address
} AiQuestion;

// A line the application adds to the conversation as the person reads it (a NOTE_INFO): the
// model is not told.
void ai_agent_note(AiAgent *a, Str text);

const AiQuestion *ai_agent_question(const AiAgent *a);
// The person's answer to the question with this request number; anything else is ignored.
// Saying no answers the call with a refusal the model reads.
void ai_agent_answer(AiAgent *a, u64 request, bool allow);
// The question shown is set aside (the thread stops, or the person moved on) as a no.

// What a thread did that is worth telling a person who is looking elsewhere.
typedef enum AiNotice {
    AI_NOTICE_NONE,
    AI_NOTICE_DONE,   // it was working and no longer is: finished, failed or stopped
    AI_NOTICE_ASKING, // it began to wait for an answer of the person
} AiNotice;

// One per thread, zeroed at first, whoever the agent is.
typedef struct AiWatch {
    bool busy, asking;
} AiWatch;

// Called with the thread's state whenever it may have changed; says what happened
// since the call before. A thread that asks is still at work: the answer it then
// gets is not a notice, the end of its turn is.
AiNotice ai_watch_step(AiWatch *w, bool busy, bool asking);

#endif
