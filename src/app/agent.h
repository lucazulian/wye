// app/agent: what agent.c, agent_ghost.c, agent_panel.c and agent_api.c share, and nothing
// else includes.
//
// The panel's state (Agent, one per project), its threads (Slot, ThreadMeta), the rows the
// conversation is laid out in, and the helpers the three files call in each other: agent.c
// runs the threads, agent_panel.c draws the panel and takes its input, agent_api.c answers
// the rest of the application (queries, the control socket, reviews, plans, delegation).
#ifndef WYE_APP_AGENT_H
#define WYE_APP_AGENT_H

#include "app/app.h"

#include "language/install.h"
#include "ai/acp.h"
#include "ai/agent.h"
#include "ai/checkpoint.h"
#include "ai/command_rules.h"
#include "ai/follow.h"
#include "office/office.h"
#include "ai/rules.h"
#include "ai/thread_file.h"
#include "ai/thread_search.h"
#include "base/base64.h"
#include "browser/browser.h"
#include "base/utf8.h"
#include "net/hosting.h"
#include "platform/command.h"
#include "platform/os.h"
#include "platform/process.h"
#include "text/markdown.h"
#include "text/markdown_cells.h"
#include "text/shown_find.h"
#include "workspace/worktree.h"

#define GHOST_REST_NS 350000000ull    // typing pauses this long before a completion is asked for
#define GHOST_QUIET_NS 60000000000ull // after a failure, nothing is asked for this long
#define GHOST_BEFORE KB(6)            // text sent from before the cursor
#define GHOST_AFTER KB(1)             // and from after it
#define GHOST_MAX 400                 // bytes of a completion
#define MAX_ATTACHED KB(64)
#define MAX_IMAGE MB(5) // Anthropic's limit for one image
// Any other file sent as itself: in base64 it stays under the 32 MB of a request to Anthropic.
#define MAX_FILE MB(20)
#define MAX_FILES 8             // sent as themselves (images, documents) in one message
#define QUEUE_SHOWN 4           // messages waiting that the panel lists; the rest are counted
#define BOXES_SHOWN 32          // the person's messages on screen, remembered for the pointer
#define CODE_BLOCKS_SHOWN 32    // code blocks on screen, remembered for the pointer
#define PICTURES_SHOWN 16       // pictures on screen, remembered for the pointer
#define CARDS_SHOWN 16          // cards of attached files on screen, remembered for the pointer
#define PINS_SHOWN 32           // marks of pinned messages on screen, remembered for tests
#define FIND_MAX 10000          // matches of the find bar in one conversation
#define SEARCH_SHOWN 200        // messages the search of the threads lists
#define COPIED_NS 1500000000ull // a Copy button says Copied this long after a click
#define REVIEW_TITLE "Agent Changes"
#define THREAD_SAVE_NS 2000000000ull // a thread at work is written at most this often
#define TINT_MS AGENT_TINT_MS        // ai.change_highlight_ms: lines an agent wrote stay tinted
#define TINT_MAX_MS AGENT_TINT_MAX_MS

// A file an agent changed, and its text from before. A deletion or a new name is proposed
// too: nothing moves on disk until it is accepted.
typedef struct Change {
    char *path, *base;
    bool created;    // it did not exist
    bool deleting;   // proposed for deletion: accepting it moves the file to the Trash
    char *to;        // a new name proposed for it, absolute; NULL for none
    char thread[40]; // the id of the thread that first proposed it
} Change;

typedef struct External {
    char name[64];
    char **argv, **env;
    // Claude Agent, which Wye downloads the first time it is chosen.
    bool builtin;
    Installer *installer;
    char progress[96];
} External;

#define BUILTIN_CLAUDE "Claude Agent"

typedef struct Row {
    Str text;
    u8 kind, status;
    bool first, blank;
    u32 note, offset; // where the text is in the transcript; NO_NOTE for the rest
    // A row laid out from Markdown. Its text is the panel's own, not the
    // transcript's: `offset` counts in what the note's rows show, a byte more
    // for each row before.
    bool rich;
    bool change;      // the mark of a changed setting: centred between two rules
    u8 md_kind, join; // MdRowKind, MdRowJoin
    u32 pad;          // bytes of indentation at its start
    const MdCellRun *runs;
    u32 run_count;
    const u8 *styles; // a row of code: the SyntaxStyle of each byte after `pad`
    i8 diff;          // a row of a ```diff block: 1 a line added, -1 one removed
    Str code;         // a row of a code block: the block's whole text, shared by its rows
    // A row of a picture: which of its rows, and the picture's size on screen.
    const char *image;
    u32 image_row;
    f32 image_w, image_h;
    // A row of the card of a file that went with a message, and which of its rows.
    const struct FileCard *card;
    u32 card_row;
    // A mark of time (ROW_DAY, ROW_TURN): what it tells of, in milliseconds since 1970.
    i64 when, since;
} Row;

// What was laid out of a note, to lay out again only the notes that changed.
typedef struct Laid {
    const u8 *text;
    u64 hash;
    u8 kind, status;
    usize rows;     // its first row, blank ones before it included
    ArenaMark mark; // the rows' arena before it
} Laid;

#define IMAGE_ROWS 14 // rows a picture takes at most
#define CARD_ROWS 3   // rows the card of an attached file takes

// A file that went with a message and has no picture, as its card shows it. `path` is the
// whole path; `first` and `last` the lines attached, from 1, or 0 for the whole file.
typedef struct FileCard {
    const char *path;
    Str name, detail;
    u32 first, last;
} FileCard;

// A line of the conversation that names the video of a browser's session
// (agent_browser.c writes it); the path follows.
#define RECORDED_LINE "Recorded the browser: "

#define NO_NOTE UINT32_MAX

// ROW_DAY: the day, or a pause, before the notes that follow, between two rules.
// ROW_TURN: when the agent ended a turn, and how long it took, at the right.
enum { ROW_HINT = 100, ROW_BUSY, ROW_DAY, ROW_TURN };

#define PAUSE_MS (30 * 60 * 1000) // a silence this long is a break in the conversation
#define STAMPS_SHOWN 64           // marks of time on screen, remembered for the pointer

typedef struct Ghost {
    // Typing in the active tab, watched for a pause.
    Tab *watch;
    usize edits;
    u32 head;
    u64 since;
    bool armed;
    // The request under way.
    ModelCall *call;
    Tab *call_tab;
    usize call_edits;
    u32 call_head;
    // What is shown: `text` begins at `start`; what was typed of it since is skipped.
    char *text;
    Tab *tab;
    Buffer *buf;
    Anchor start;
    u32 shown_at;
    bool stale; // something else set the inlays of the view
    u64 quiet_until_ns;
} Ghost;

// A file or a selection that goes with the next message, shown as a chip in
// the field.
typedef struct Attachment {
    char *name;  // as the transcript shows it: path, or path:first-last
    char *block; // the text it adds in front of the message; "" for a file sent as itself
    // A file sent as itself (an image, a PDF, any file that is not text): its bytes in base64,
    // or NULL; and its type, a string of ai_file_mime's table.
    char *data;
    const char *mime;
    // The file it is of and its lines there, counted from 1, for a click to go to; a whole
    // file has no lines, and what is not of a file no path.
    char *path;
    u32 first, last;
    RectF chip, close;
} Attachment;

typedef Array(Attachment) Attachments;

// A sign-in to an external agent that runs in a terminal of the dock.
typedef struct Login {
    u32 mark; // the terminal's (terminal_mark)
    AcpAgent *acp;
} Login;

// What a thread is besides its conversation: who it is on disk and where it works. The
// thread shown keeps its own in Agent, the others in their Slot.
typedef struct ThreadMeta {
    char id[40];
    char root[1024];     // a folder of its own (in a worktree); empty: the project's
    char worktree[1024]; // the top of that worktree
    char branch[160];    // that worktree's branch, and what it started from
    char base[160];
    // Another worktree of the repository where its agent was last at a file: one the agent
    // made by itself, inside the project's folder. Empty while it is at its own files. And
    // what is checked out there, read again at each file.
    char seen[1024];
    char seen_branch[160];
    char mode[16];        // its permission mode; empty: the settings' default
    char review[256];     // the review it talks about (its base); empty for none
    char proposals[1024]; // what became of the comments it proposed (review_agent.c)
    char session[256];    // an external agent's session from an earlier run, to load
    char parent[40];      // the thread that delegated it (a delegate call); empty for none
    AgentPlan plan;       // the plan it wrote in plan mode, with the person's comments
    u64 plan_revision;    // changes with every change of the plan or of its comments
    i64 created;
    i64 active;  // when something last changed in it, seconds since 1970
    bool unseen; // finished or failed since the person last looked at it
    u64 saved;   // the signature of what was last written
    u64 save_ns; // when it was last written
    // A thread from an earlier run whose external agent has not started yet: what it showed
    // and what waited, handed to the agent when it starts.
    Transcript history;
    MessageQueue held;
    // What its tools see: the project, or its worktree. Made on first use, owned; it moves
    // with the thread between Agent and its Slot.
    ToolEnv *env;
    // The web as its tools have it: the rules, and the sites the person said yes to in this
    // thread. Made with env, owned, and it moves with the thread as env does.
    WebEnv *web;
    ProjectSnapshot *project;      // its worktree's files; NULL for the project's
    ProjectSnapshot *next_project; // scanned since, taken when the thread is idle
    bool scanning;
    bool making;        // its worktree is being made
    char *start_prompt; // sent once the worktree is made (a thread started by a script)
    // The git data its commands may write to commit in its worktree (worktree_git_paths), held
    // here for env; NULL until it is first looked up, and for a thread without a worktree.
    Arena *git_arena;
    char git_for[1024]; // the worktree they are of
    u8 said_state;      // the ThreadState a screen reader was last told of
} ThreadMeta;

// A thread's web environment as it is allocated: the folder of its browser is kept with it,
// so that it stays where it is when the thread moves between Agent and its Slot.
typedef struct ThreadWeb {
    WebEnv env; // first: ThreadMeta.web points here, and is freed as this
    char browser_dir[1200];
    // `wye ctl --socket PATH mcp THREAD`, for an external agent.
    char self[1100], socket[1100];
    const char *offer[7];
} ThreadWeb;

// What a thread's tools are given as their `user`: the application, and whose they are.
typedef struct ThreadCtx {
    App *app;
    char id[40];
} ThreadCtx;

// A thread kept aside while another is shown; it goes on working.
typedef struct Slot {
    int chosen;
    char model[128], config_model[128];
    char name[64]; // given by the person; empty: from its first message
    AiAgent *thread;
    AiConfig *thread_config;
    AcpAgent *acp;
    f64 scroll;
    bool follow;
    u64 seen_revision;
    // Its field, with what was typed and attached there; NULL until it is first
    // shown. Kept apart from live(), which only reads.
    Buffer *input_buf;
    Editor *input;
    EditorView input_view;
    Attachments attached;
    usize attached_bytes;
    u32 editing; // as Agent's
    ThreadMeta meta;
} Slot;

// A delegate call of a thread's agent (ai/tools.h), and the thread made for it. The call only
// asks: the thread is made by agent_tick, never while an agent is being polled, since making
// one grows the array of slots.
typedef enum DelegationPhase {
    DELEGATION_ASKED,     // the thread is to be made
    DELEGATION_RUNNING,   // it was made and given its task
    DELEGATION_CANCELLED, // the call was given up: its turn is to be stopped
} DelegationPhase;

typedef struct Delegation {
    u64 handle;
    char parent[40], child[40];
    char title[TOOL_DELEGATE_TITLE_MAX + 1];
    char worktree[64];
    char *task;
    u8 mode; // a ToolMode
    u8 phase;
    char error[200]; // why the thread could not be made or given its task
} Delegation;

typedef struct Agent Agent;
// What the list of threads offered, by the items' ref.
typedef struct Listed {
    char id[40];
    i32 open; // the slot, or -1
} Listed;

// What the search of the threads offered, by the items' ref: a message of a thread.
typedef struct Searched {
    char id[40];
    u32 note;
} Searched;

struct Agent {
    Array(Listed) listed; // what the list of threads offered, by the items' ref
    AiConfig config;
    char model[128]; // chosen in the panel for this run; empty: the settings'
    bool completions;
    ToolEnv env;
    McpServer **servers; // as many as the settings name
    u32 server_count;
    char *server_config;       // the settings they were started from
    Array(External) externals; // from the settings, then Claude Agent
    char *external_config;
    int chosen; // -1: the model; else an external agent
    AiAgent *thread;
    AiConfig *thread_config; // what `thread` was made with: its own, as each thread keeps its model
    AcpAgent *acp;
    u64 asked; // the agent's question that is on screen
    bool asking;
    u64 seen_revision;
    const Transcript *seen;
    // What is typed, and what goes with it.
    Buffer *input_buf;
    Editor *input;
    EditorView input_view;
    Attachments attached;
    usize attached_bytes;
    // What was last copied from a file, and the attachment it would be: pasted in the field,
    // it goes in as its file and lines rather than as text (agent_note_copy).
    char *copied_text, *copied_name, *copied_block, *copied_path;
    u32 copied_first, copied_last;
    // The next paste in the field is text whatever it is.
    bool paste_plain;
    // 1 + the person's note whose message is in the field, to be sent again in
    // its place; 0 when the field holds a new message.
    u32 editing;
    bool drop_lit; // a file is being dragged over the panel
    // The panel.
    Array(Row) rows;
    const Transcript *rows_of;
    u64 rows_revision;
    u32 rows_cols;
    int rows_hint;
    bool rows_busy;
    Arena *rows_arena;  // the text and runs of the rows laid out from Markdown
    Array(Laid) laid;   // one for each note in the rows
    usize note_rows;    // the rows up to the end of the last note
    u32 rows_images;    // app->image_revision they were laid out at
    u64 rows_proposals; // review_agent_revision they were laid out at
    i64 rows_day;       // the local day they were laid out on: Today is Yesterday after midnight
    char link[512];     // the link that was pressed on, followed if the pointer does not move
    f64 scroll;
    bool follow;
    RectF list, box, chooser, top_button, review, accept_all, reject_all;
    RectF find_button;                     // the lens left of top_button: Find in Thread
    RectF option_buttons[ACP_MAX_OPTIONS]; // the agent's other choices, under the field
    RectF model_button;                    // the model, at the right of them
    RectF mode_button;                     // the thread's permission mode, beside it
    RectF where_button;                    // where the thread works: its branch
    char where_label[160];                 // what that button says
    char tip_shown[1400]; // the small box drawn over a control or under a tab; "" for none
    RectF stop_button, attach_button;
    RectF send_button; // in the message box while the agent is idle, where Stop stands
    // The code blocks on screen in the last frame, and the Copy button of the one under the
    // pointer; the block's text is the rows', valid until they are laid out again.
    struct {
        RectF rect;
        Str code;
    } code_blocks[CODE_BLOCKS_SHOWN];
    u32 code_blocks_shown;
    RectF code_copy;
    i32 code_copy_block; // the block the button is on; -1 for none
    u32 menu_code;       // the block the context menu was opened on, from 1; 0 for none
    // The pictures on screen in the last frame, whole, and their files; the paths are the
    // rows', valid until they are laid out again.
    struct {
        RectF rect;
        const char *path;
    } pictures[PICTURES_SHOWN];
    u32 pictures_shown;
    // The cards of attached files on screen in the last frame, whole, as the pictures.
    struct {
        RectF rect;
        const FileCard *card;
    } cards[CARDS_SHOWN];
    u32 cards_shown;
    char menu_picture[1024]; // the picture the context menu was opened on; "" for none
    u64 code_copied_ns;      // when a block was copied with its button: it says Copied a moment
    const char *code_copied; // the text of that block
    RectF follow_button;     // Follow, lit while the editors follow the agent
    RectF ask_review, ask_explain; // a thread about a review: Review and Explain
    // The messages waiting, over the field: a row each, with a button that
    // sends it now and a cross that takes it out.
    RectF queue_rows[QUEUE_SHOWN], queue_now[QUEUE_SHOWN], queue_close[QUEUE_SHOWN];
    u32 queue_shown;
    // Text of the conversation selected with the mouse, from anchor to head.
    TranscriptPoint sel_anchor, sel_head;
    bool selected, selecting;
    const Transcript *sel_of;
    u32 menu_note;                  // 1 + the note the context menu was opened on; 0 for none
    f32 rows_x, rows_indent, row_h; // where the rows were drawn, to find what is clicked
    f32 user_indent;                // of the person's messages, inside their frames
    // The frames of the person's messages on screen, and the Edit button of the
    // one under the pointer.
    RectF boxes[BOXES_SHOWN];
    u32 box_notes[BOXES_SHOWN], boxes_shown;
    RectF edit_button;
    u32 edit_note;
    // The marks of time on screen in the last frame and what each said, for the pointer and
    // for tests. The one under the pointer says all of the date.
    RectF stamps[STAMPS_SHOWN];
    char stamp_text[STAMPS_SHOWN][96];
    u32 stamps_shown;
    RectF undo_button; // beside the last change of the agent's settings, while it can go back
    // The marks of pinned messages on screen in the last frame, from the top, and the notes
    // they are on: a mark is pressed to take the pin away. The message under the pointer that
    // has none is offered one at the same place.
    RectF pins[PINS_SHOWN];
    u32 pin_notes[PINS_SHOWN];
    u32 pins_shown;
    RectF pin_button;
    u32 pin_note;
    // Find: what the find bar looks for in the conversation shown, and its matches as parts of
    // the rows. The rows are read only while the panel is drawn, right after they are laid
    // out: a search or rows that changed (find_stale) and a step to another match (find_step)
    // wait for the next frame.
    Search *find;          // NULL while nothing is looked for
    ShownSpans find_spans; // the matches, as of the rows when they were last looked for
    u32 find_count;
    i32 find_hit;            // the match chosen; -1 for none
    TranscriptPoint find_at; // where it begins, to stay on it when the rows change
    bool find_stale;         // the matches are to be looked for again
    bool find_newest;        // and the last one chosen then, not the one at find_at
    i32 find_step;           // matches to go forward (back, when negative) in the next frame
    bool find_show;          // the next frame scrolls to the match chosen
    RectF find_rect;         // the first part of the match chosen, when it is on screen
    RectF find_area;         // where the bar stands, above the conversation; empty without it
    u32 show_note;           // 1 + a note the next frame scrolls to; 0 for none
    // The search of every thread: the messages it looks in, while its list is open, and what
    // the list offered.
    ThreadIndex *search;
    Array(Searched) searched;
    u32 option_shown;
    int hovered; // the control under the pointer, to light it up
    // The threads. The one shown lives in the fields above; slots[current] is
    // only filled while another one is shown.
    Array(Slot) slots;
    // Sign-ins running in a terminal: the terminal's mark and the agent that waits for it.
    Array(Login) logins;
    u32 login_mark;
    u32 current;
    char thread_name[64];  // of the thread shown
    ThreadMeta meta;       // of the thread shown
    ThreadCtx ctx;         // the `user` of `env`, which belongs to no thread
    char *threads_dir;     // where the project's threads are kept; NULL: they are not
    bool keep_threads;     // ai.keep_threads
    bool project_rules;    // ai.project_rules: the rules file goes to Wye Agent
    char rules_root[1024]; // the folder whose rules file the panel names, and when it looked
    char rules_file[40];   // the name it found; "" for none
    u64 rules_ns;
    void *rules_project;   // app->project when it looked: a scan looks again
    char **notify_command; // ai.notify_command: run when a thread finishes or asks
    u32 badge;             // the count last put on the application's icon
    bool trusted;          // the person trusted the project's folder: commands may run
    u8 default_mode;       // ai.permission_mode, a ToolMode
    bool command_network;  // ai.command_network
    // ai.allowed_commands and ai.denied_commands, with the project's own allow rules.
    CommandRules command_rules;
    u32 command_timeout; // ai.command_timeout, seconds
    u64 asked_ai;        // the question of Wye's agent that is on screen
    bool sandbox;        // commands can be confined on this system
    // What each thread was doing, to tell the person when one finishes or asks.
    // watched[k] is whose state watch[k] holds: the slots move when one is closed.
    Array(AiWatch) watch;
    Array(const void *) watched;
    u64 spin_step;          // the step of the working marks last drawn
    Array(RectF) slot_tabs; // the tabs drawn, from the first one shown
    u32 first_tab;          // the thread of slot_tabs.items[0]
    RectF strip;            // where the tabs are drawn
    // A tab pressed and, once the pointer has gone far enough, on its way to another place
    // of the strip. It is the tab of the thread shown: the press chose it.
    bool tab_pressed, tab_moving;
    f32 tab_x0, tab_y0, tab_x, tab_y;
    // Proposed changes.
    Array(Change) changes;
    bool review_stale;
    bool jump; // after the next build, to the first change at or after:
    u32 jump_index, jump_row;
    ViewHooks review_hooks; // the review's headers of deletions and new names
    // Following: the editors go where the agent of the thread shown reads and writes, until
    // the person does something in them.
    bool following;
    bool follow_always; // ai.follow: following starts again with each message sent
    bool asked_now;     // the event being handled sent the agent a message
    u64 tint_ns;        // ai.change_highlight_ms: how long the lines last written stay tinted
    u64 tint_until_ns;  // when the last tint is gone: frames are drawn until then
    u64 here_ns;        // OpenDoc.agent_ns of the last place marked: where the agent is
    // The file an external agent said it changes, while it works: what changes in it on disk
    // is its doing (agent_disk_changed). wrote_follow: it was the thread followed.
    char wrote_path[1024];
    bool wrote_follow;
    Ghost ghost;
    // The git folder every worktree of the project's repository shares, looked up once;
    // empty when there is none.
    char common[1024];
    bool common_read;
    // Delegation: ai.max_delegates, the threads one thread may have at work at once (0: no
    // delegate tool), and the calls under way.
    u32 max_delegates;
    Array(Delegation) delegations;
    u64 delegation_handles;
    // The plan of the thread shown: the step a comment is being written on (AGENT_PLAN_WHOLE
    // for the whole plan), and what its card was laid out from.
    u32 plan_step;
    u64 rows_plan;
    // MCP: where the views of MCP Apps open, what ai.mcp_apps says of them, the sign-in page
    // each server last sent the browser to (a hash, so that it opens once), and the question
    // of a view's tool call on screen.
    McpAppHost *apps;
    bool open_apps;
    u64 *signin_opened;
    u64 asked_app;
    char recording[1300]; // the video whose card was clicked, while the person is asked
    bool asking_app;
};

typedef enum WhereKind {
    WHERE_PROJECT, // the project's folder
    WHERE_OWN,     // the worktree Wye made for it
    WHERE_SEEN,    // a worktree its agent made by itself
} WhereKind;
typedef enum WorkKind {
    WORK_REVIEW, // review the branch since its base, in this window
    WORK_MERGE,  // merge it into the branch the project has checked out
    WORK_SQUASH, // the same, staged and not committed
    WORK_PULL,   // push it to origin and open a pull request
} WorkKind;

// agent_choose_what's `what`. CHOOSE_ALL: the agent's models, Wye's, the other agents.
// CHOOSE_MODEL: the models of what is in use only, for the selector under the field. CHOOSE_AGENT:
// what to talk to, for the menu at the top of the panel.
enum { CHOOSE_ALL, CHOOSE_MODEL, CHOOSE_AGENT };

// agent.c
void agent_add_selection(App *app);
void agent_attached_add(Agent *a, Str name, Str block);
void agent_attached_place(Agent *a, const char *path, u32 first, u32 last);
void agent_attached_remove(Agent *a, usize index);
bool agent_busy(const Agent *a);
Change *agent_change_for(Agent *a, const char *path);
void agent_choose(App *app);
void agent_choose_what(App *app, int what);
void agent_chosen(App *app, const PickItem *item, Str text);
void agent_clock_text(i64 ms, bool seconds, char *out, usize cap);
bool agent_completions_usable(const Agent *a);
void agent_delete_answered(App *app, const PickItem *item, Str text);
void agent_draw_asking(App *app, f32 cx, f32 cy, f32 size, Color under);
void agent_draw_spinner(App *app, f32 cx, f32 cy, f32 radius, Color c);
void agent_draw_unseen(App *app, f32 cx, f32 cy, f32 size, Color c);
void agent_edit_cancel(App *app);
void agent_edit_message(App *app, int which);
bool agent_editing_note(Agent *a, u32 *note);
void agent_env_apply(App *app, ThreadMeta *m);
void agent_follow_set(App *app, bool on);
void agent_full_time(i64 ms, char *out, usize cap);
void agent_ghost_accept(App *app);
// Once per loop: asks for a completion when the cursor has rested, and shows what came.
void agent_ghost_tick(App *app);
void agent_ghost_cancel(Ghost *g);
void agent_ghost_drop(App *app);
const char *agent_installing(const Agent *a);
void agent_layout_rows(App *app, u32 cols);
Slot agent_live(const Agent *a);
void agent_mark_written(App *app, OpenDoc *od, u32 at, u32 end);
ThreadMeta *agent_meta_at(Agent *a, u32 k);
ToolEnv *agent_meta_env(App *app, ThreadMeta *m);
ThreadMeta *agent_meta_of_id(Agent *a, const char *id);
void agent_mode_choose(App *app);
const char *agent_mode_label(App *app, const ThreadMeta *m);
void agent_mode_set(App *app, ToolMode mode);
const char *agent_name(const Agent *a);
AiAgent *agent_new_ai_thread(App *app, AiConfig **config, const char *model, ToolEnv *env);
bool agent_next_attention(App *app);
void agent_open_worktree_window(App *app);
Str agent_pasted_dir(App *app, Arena *arena);
void agent_pick_option(App *app);
void agent_queue_edit(App *app, int which);
void agent_queue_empty(App *app);
void agent_queue_send_now(App *app, int which);
void agent_queue_take_out(App *app, int which);
void agent_renamed(App *app, const PickItem *item, Str text);
void agent_resolve_all(App *app, bool accept);
void agent_resolve_here(App *app, bool accept);
void agent_review_open(App *app);
char *agent_rules_file(Arena *arena);
void agent_send(App *app);
bool agent_set_text(App *app, OpenDoc *od, Str text, u32 *at, u32 *end);
AgentActivity agent_slot_activity(const Slot *s);
u32 agent_slot_add(Agent *a, const Slot *like);
const char *agent_slot_agent_name(const Agent *a, const Slot *s);
bool agent_slot_asking(const Slot *s);
Slot agent_slot_at(const Agent *a, u32 k);
bool agent_slot_busy(const Slot *s);
void agent_slot_close(App *app, u32 k);
Str agent_slot_draft(const Agent *a, u32 k, const Slot *s, Arena *arena);
void agent_slot_move(App *app, u32 from, u32 to);
void agent_slot_new(App *app);
const MessageQueue *agent_slot_queue(const Slot *s);
void agent_slot_rename(App *app);
ThreadState agent_slot_state(const Slot *s);
void agent_slot_switch(App *app, u32 k);
void agent_slot_title(const Slot *s, char *out, usize cap);
const Transcript *agent_slot_transcript(const Slot *s);
u64 agent_spin_step(const App *app);
void agent_start_external(App *app);
void agent_stop(App *app);
// The line under the conversation: tokens in and out, the speed of the answers, how much of
// the model's window the conversation fills, the cost. "" while nobody said any of them.
void agent_usage_text(const Agent *a, char *out, usize cap);
// Compact Thread: the thread shown is summarised for its model, when it is Wye Agent's.
void agent_compact(App *app);
bool agent_tab_drop_before(const Agent *a, f32 x, f32 y, u32 *before);
void agent_tab_label(const Agent *a, u32 k, char *out, usize cap);
f32 agent_tab_mark_width(App *app, const Agent *a, u32 k);
f32 agent_tab_width(App *app, u32 k, f32 fair, f32 pad, f32 close_w);
ToolMode agent_thread_mode(App *app, const ThreadMeta *m);
void agent_thread_scan(App *app, ThreadMeta *m);
WhereKind agent_thread_where(App *app, const ThreadMeta *m, char *branch, usize cap,
                             const char **folder);
void agent_search_threads_open(App *app);
void agent_show_note(App *app, u32 note);
void agent_threads_list_open(App *app);
i32 agent_timed_row_at(Agent *a, f32 x, f32 y);
Transcript *agent_transcript(Agent *a);
void agent_trust_ask(App *app);
void agent_undo_change(App *app);
const char *agent_unusable(const Agent *a);
void agent_use_option(App *app, u32 which);
MessageQueue *agent_waiting(Agent *a);
u32 agent_waiting_count(Agent *a);
void agent_where_text(App *app, const ThreadMeta *m, char *out, usize cap);
void agent_work_choose(App *app);
void agent_work_start(App *app, WorkKind kind);
void agent_worktree_named(App *app, const PickItem *item, Str text);
u32 agent_worktree_slot(App *app, Str text, const Slot *like);

// agent_panel.c
const char *agent_rules_shown(App *app, const char *root);
void agent_stamps_in_order(const Agent *a, u32 order[STAMPS_SHOWN]);
int agent_toggle_icon(const char *id, const char *name);
int agent_toggle_on(const AcpOption *o);

// agent_api.c
void agent_delegate_cancel(void *user, u64 handle);
bool agent_delegate_poll(void *user, u64 handle, Arena *arena, Str *result, bool *is_error);
u64 agent_delegate_start(void *user, const ToolDelegation *d, const char **error);
bool agent_delegation_offered(App *app, const ThreadMeta *m);
void agent_delegation_remove(Agent *a, usize i);
void agent_delegations_tick(App *app);
void agent_plan_comment_choose(App *app);
void agent_plan_link(App *app, Str what);
void agent_plan_open(App *app);
bool agent_plan_open_now(App *app, bool working);
void agent_plan_verdict(App *app, AgentPlanVerdict verdict);
i32 agent_slot_of(Agent *a, Str id);
const char *agent_thread_plan_write(void *user, Str plan);

#endif
