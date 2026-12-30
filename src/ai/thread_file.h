// ai/thread_file: a thread of the agent panel as a file, so that it outlives the run that
// started it. One JSON file per thread, in a folder per project
// (<config_dir>/threads/<hash of the project's folder>/<id>.json, see config_threads_dir).
// Headless.
//
// What is kept: the thread's name and what it talks to, what the person sees of the
// conversation (the transcript), what the model is sent (the conversation, for Wye's own
// agent, with its summary once it was compacted), the messages still waiting, the draft in its
// field, and for an external agent the session it may be able to load again. Images in the messages
// waiting are not kept.
//
// The files are written by Wye but read back as hostile input: a file that does not decode is
// left alone and listed as broken, never trusted in part.
#ifndef WYE_AI_THREAD_FILE_H
#define WYE_AI_THREAD_FILE_H

#include "ai/agent.h"
#include "ai/agent_plan.h"

#define THREAD_FILE_VERSION 1
#define THREAD_FILE_MAX MB(64)  // bytes of one file
#define THREAD_NOTES_MAX 200000 // notes of one transcript
#define THREAD_MESSAGES_MAX 200000
#define THREADS_LISTED 1000 // files of one folder that are read

// What a thread is doing, as the panel, the list, the status bar and scripts see it. The order
// is that of what most needs the person: a thread that asks first.
typedef enum ThreadState {
    THREAD_IDLE,    // nothing under way, nothing new
    THREAD_WORKING, // a turn is under way
    THREAD_DONE,    // a turn ended since the person last looked at the thread
    THREAD_FAILED,  // the last turn ended in an error, not yet looked at
    THREAD_ASKING,  // waiting for the person's answer
    THREAD_STATE_COUNT,
} ThreadState;

const char *thread_state_name(ThreadState s); // "idle", "working", "done", "failed", "asking"
bool thread_state_parse(Str name, ThreadState *out);
// Whether a thread in this state waits for the person.
bool thread_state_wants_person(ThreadState s);

typedef struct ThreadRecord {
    char id[40];           // [a-z0-9-], also the file's name
    char name[64];         // given by the person; empty: from the first message
    char agent[64];        // an external agent's name; empty for Wye's own agent
    char model[128];       // Wye's own agent: the model it talks to
    char session[256];     // an external agent: the session it opened
    char root[1024];       // the folder it works in: the project's, or the same one in its worktree
    char worktree[1024];   // the top of its worktree; empty when it has none
    char branch[160];      // the branch of its worktree
    char base[160];        // what that branch started from
    char seen[1024];       // another worktree of the repository its agent was last at, one it
                           // made by itself; empty while it is at its own files
    char seen_branch[160]; // what was checked out there
    char mode[16];         // its permission mode (see ai/command.h); empty for the default
    char review[256];      // the review it talks about (its base, as review_base_spec writes
                           // it); empty for a thread about nothing in particular
    char proposals[1024];  // what became of the comments it proposed: "1:accepted,3:dismissed"
    char parent[40];       // the thread that delegated it (a delegate call); empty for none
    AgentPlan plan;        // the plan it wrote in plan mode, and the comments on it; owned
    i64 created, updated;  // seconds since 1970
    bool archived;         // closed: listed, not shown as a tab
    bool unseen;           // finished or failed since the person last looked
    bool shown;            // the one the panel showed
    i32 order;             // place among the open threads' tabs
    Str draft;             // what was typed in its field and not sent; owned
    Transcript transcript;
    AiConversation conversation;
    MessageQueue queue;
} ThreadRecord;

void thread_record_free(ThreadRecord *r);
// A new identifier, different from every other one this process or another made.
void thread_new_id(char *out, usize cap);
bool thread_id_valid(Str id);

// The record as JSON.
void thread_encode(const ThreadRecord *r, ByteBuf *out);
// Fills *out (zeroed first) from JSON. False, with why in *error (in arena), and nothing
// allocated, when the text is not a thread this version can read. Tool calls left running
// when the file was written are marked failed, and a conversation that ends with calls never
// answered gets answers saying so, so that a provider accepts it again.
bool thread_decode(Str json, ThreadRecord *out, Arena *arena, Str *error);

// <dir>/<id>.json, written whole or not at all. The folder is made when missing.
bool thread_save(const char *dir, const ThreadRecord *r);
bool thread_load(const char *dir, const char *id, ThreadRecord *out, Arena *arena, Str *error);
bool thread_delete(const char *dir, const char *id);

// A picture pasted into a message has no file of its own; it is kept as
// <dir>/pasted-<the first 16 hex digits of its SHA-256>.<ext>, so that the transcript can draw
// it as it draws an attached file, also after a restart, and the same picture is kept once.
// ext is "png", "jpg", "gif" or "webp". The folder is made when missing. Fills name (the
// file's name, without the folder) and returns true when the file is there.
#define THREAD_IMAGE_NAME_MAX 32
bool thread_save_image(const char *dir, Str bytes, const char *ext,
                       char name[THREAD_IMAGE_NAME_MAX]);
// Whether a name is one thread_save_image gives: nothing else is looked for in its folder.
bool thread_image_name_valid(Str name);

// What the list of threads shows of one, without keeping the whole of it.
typedef struct ThreadSummary {
    char id[40], name[64], agent[64];
    char branch[160]; // of its worktree, else of the worktree its agent was last seen in
    char title[96];   // the name, or the start of the first message
    i64 created, updated;
    bool archived, unseen, broken; // broken: the file does not decode
    bool failed;                   // its last note is an error
    i32 order;
    u32 messages; // the person's
} ThreadSummary;

// Every thread of the folder, the last updated first; in arena. 0 when there is no folder.
u32 thread_list(const char *dir, Arena *arena, ThreadSummary **out);

// The title a thread shows: its name, the start of its first message, or "New Thread".
void thread_title(Str name, const Transcript *t, char *out, usize cap);

#endif
