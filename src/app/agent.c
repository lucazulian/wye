// Inline completions and the agent panel.
//
// The thinking is in src/ai, which knows nothing of windows: this file gives
// it the project (a ToolEnv over the open documents), shows the conversation,
// and keeps what an agent proposes apart from what the person has accepted.
//
// A proposed edit is applied to the file's buffer, never to the disk. For
// every file an agent touched, the text from before is kept as its baseline:
// the changes to review are the difference between the two. Accepting a change
// moves it into the baseline, rejecting it puts the baseline's lines back.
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
#include "base/base64.h"
#include "browser/browser.h"
#include "base/utf8.h"
#include "net/hosting.h"
#include "platform/command.h"
#include "platform/os.h"
#include "platform/process.h"
#include "text/markdown.h"
#include "text/markdown_cells.h"
#include "workspace/worktree.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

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

static void meta_new(ThreadMeta *m);
static void where_seen(App *app, const char *id, const char *abs);
static void save_slot(App *app, u32 k, bool archived);
static i32 slot_of(Agent *a, Str id);
static const char *plan_write(void *user, Str plan);
static u64 delegate_start(void *user, const ToolDelegation *d, const char **error);
static bool delegate_poll(void *user, u64 handle, Arena *arena, Str *result, bool *is_error);
static void delegate_cancel(void *user, u64 handle);
static void delegations_tick(App *app);
static void plan_link(App *app, Str what);
static bool plan_open_now(App *app, bool working);
static bool delegation_offered(App *app, const ThreadMeta *m);
static void plan_verdict(App *app, AgentPlanVerdict verdict);
static void plan_comment_choose(App *app);
static void plan_open(App *app);
static u32 slot_add(Agent *a, const Slot *like);
static void delegation_remove(Agent *a, usize i);

static void wake(void *user) {
    platform_wake();
}

// --- the project, as the tools see it ------------------------------------------------------

static Change *change_for(Agent *a, const char *path) {
    for (usize i = 0; i < a->changes.len; i++)
        if (!strcmp(a->changes.items[i].path, path)) return &a->changes.items[i];
    return NULL;
}

// The change whose new name is this path, if one is proposed.
static Change *change_to(Agent *a, const char *path) {
    for (usize i = 0; i < a->changes.len; i++)
        if (a->changes.items[i].to && !strcmp(a->changes.items[i].to, path))
            return &a->changes.items[i];
    return NULL;
}

static void change_remove(Agent *a, usize index) {
    free(a->changes.items[index].path);
    free(a->changes.items[index].base);
    free(a->changes.items[index].to);
    array_remove(&a->changes, index);
    a->review_stale = true;
}

// A file proposed under a new name is the agent's under both until the rename is accepted.
static const char *own_name(App *app, const char *abs) {
    Change *c = app->agent ? change_to(app->agent, abs) : NULL;
    return c ? c->path : abs;
}

static bool open_text(void *user, const char *abs, Arena *arena, Str *out) {
    App *app = ((ThreadCtx *)user)->app;
    OpenDoc *od = app_find_doc(app, own_name(app, abs));
    if (!od || od->multi || od->title) return false;
    *out = rope_to_str(buf_text(od->doc->buf), arena);
    return true;
}

static u32 open_texts(void *user, Arena *arena, OpenText **out) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    // The thread's own folder: the project's, or its worktree's.
    Str root = str_from_cstr(app->root);
    for (u32 k = 0; app->agent && k < app->agent->slots.len; k++) {
        ThreadMeta *m =
            k == app->agent->current ? &app->agent->meta : &app->agent->slots.items[k].meta;
        if (m->env && m->env->user == user && m->root[0]) root = str_from_cstr(m->env->root);
    }
    OpenText *open = arena_alloc_n(arena, OpenText, app->docs.len + 1);
    u32 n = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        Str path = str_from_cstr(od->path ? od->path : "");
        if (od->multi || od->title || !str_starts_with(path, root) || path.len <= root.len + 1 ||
            path.ptr[root.len] != '/')
            continue;
        open[n++] = (OpenText){str_sub(path, root.len + 1, path.len), *buf_text(od->doc->buf)};
    }
    *out = open;
    return n;
}

// Replaces the whole text of a document as one undo step that touches only what differs:
// bytes [*at, *end) of the new text. False when nothing does.
static bool set_text(App *app, OpenDoc *od, Str text, u32 *at, u32 *end) {
    ArenaMark scratch = scratch_begin(NULL);
    Str now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    FollowSpan span = follow_span(now, text);
    bool differs = span.start != now.len || span.start != text.len;
    if (differs) {
        Replacement r = {(u32)span.start, (u32)span.old_end,
                         str_sub(text, span.start, span.new_end)};
        app_edit_doc(app, od, &r, 1);
    }
    *at = (u32)span.start;
    *end = (u32)span.new_end;
    scratch_end(scratch);
    return differs;
}

// The file gets a tab, so that it can be seen, saved and closed like any
// other; in the background, and never among the terminals.
static void show_in_background(App *app, OpenDoc *od) {
    Pane *keep = app->win->active_pane;
    if (keep == app->win->dock && app->win->last_pane) app->win->active_pane = app->win->last_pane;
    if (app->win->active_pane != app->win->dock) app_view_of(app, od);
    app->win->active_pane = keep;
}

// Whether the editors follow this thread: following is on and it is the thread shown.
static bool followed(const Agent *a, const ThreadCtx *ctx) {
    return a->following && !strcmp(ctx->id, a->meta.id);
}

// Brings the tab of a document to the front of the editors, with the cursor at `offset` when
// `place` says so. The keyboard stays where it is: in the message, or in a terminal.
static void follow_to(App *app, OpenDoc *od, bool place, u32 offset) {
    Pane *keep = app->win->active_pane;
    Focus focus = app->win->focus;
    if (keep == app->win->dock && app->win->last_pane) app->win->active_pane = app->win->last_pane;
    if (app->win->active_pane != app->win->dock) {
        Tab *t = app_view_of(app, od);
        app_reveal_tab(app, t);
        if (place && t->kind == TAB_TEXT)
            editor_set_cursor(t->ed, MIN(offset, buf_len(od->doc->buf)));
        app->win->focus = focus;
    }
    if (keep == app->win->dock) app->win->active_pane = keep;
    app->dirty = true;
}

// What an agent did at bytes [at, end) of a document, for agent_mark.
typedef enum MarkKind {
    MARK_READ,     // read
    MARK_PROPOSED, // written through Wye: a change to review
    MARK_ON_DISK,  // written on disk by the agent itself
} MarkKind;

// Bytes [at, end) of a document are where an agent last was in it: tinted for a while, and
// what it proposed marked in the gutter until the change is accepted or rejected. Anchors, so
// that the place stays the same text whatever is typed around it.
static void mark_place(App *app, OpenDoc *od, u32 at, u32 end, MarkKind kind) {
    Agent *a = app->agent;
    Buffer *buf = od->doc->buf;
    od->agent_mark = true;
    od->agent_read = kind == MARK_READ;
    od->agent_bar = kind == MARK_PROPOSED;
    od->agent_from = buf_anchor_at(buf, at, BIAS_RIGHT);
    od->agent_to = buf_anchor_at(buf, end, BIAS_LEFT);
    od->agent_ns = app->now_ns;
    od->agent_fade_ns = a->tint_ns;
    a->here_ns = app->now_ns;
    a->tint_until_ns = MAX(a->tint_until_ns, app->now_ns + a->tint_ns);
    app->dirty = true;
}

static void mark_written(App *app, OpenDoc *od, u32 at, u32 end) {
    mark_place(app, od, at, end, MARK_PROPOSED);
}

// The bars of files with no change left to review are taken away.
static void marks_settle(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->agent_bar && !(od->path && change_for(app->agent, od->path))) od->agent_bar = false;
    }
}

static bool busy(const Agent *a);

bool agent_mark_of(App *app, const OpenDoc *od, AgentMark *out) {
    Agent *a = app->agent;
    *out = (AgentMark){0};
    if (!a || !od || !od->agent_mark || od->multi) return false;
    const Buffer *buf = od->doc->buf;
    follow_lines(buf_text(buf), buf_anchor_offset(buf, od->agent_from),
                 buf_anchor_offset(buf, od->agent_to), &out->first, &out->last);
    f32 fade = follow_fade(od->agent_ns, app->now_ns, od->agent_fade_ns);
    // The last place of an agent at work stays lit, more faintly, until it goes elsewhere.
    bool here = od->agent_ns == a->here_ns && busy(a);
    out->read = od->agent_read;
    out->tint = here ? MAX(fade, 0.35f) : fade;
    out->bar = od->agent_bar || (!od->agent_read && fade > 0);
    if (here || fade > 0)
        snprintf(out->label, sizeof out->label, "AGENT \xc2\xb7 %s",
                 od->agent_read ? "reading" : "writing");
    out->shown = out->bar || out->tint > 0 || out->label[0];
    return out->shown;
}

void agent_label_draw(App *app, const EditorView *view, RectF clip) {
    if (!view->agent_label_shown || !view->agent.label[0]) return;
    FontMetrics m = fontset_metrics(app->win->fonts);
    Str label = str_from_cstr(view->agent.label);
    f32 h = MIN(m.line_height, ceilf(fontset_metrics(app->win->ui_fonts).line_height + px(app, 4)));
    f32 w = ui_badge_width(app, label);
    // After the end of the line, or against the right edge when the line reaches it.
    f32 x = MIN(view->agent_label_x + 2 * px(app, UI_PAD),
                view->agent_label_right - w - px(app, UI_PAD));
    RectF box = {roundf(x), roundf(view->agent_label_y + (m.line_height - h) * 0.5f), w, h};
    gfx_clip(app->win->renderer, &clip);
    // Opaque under the badge's light fill, so that the text of a long line does not show.
    gfx_rect_styled(app->win->renderer, box, g_theme.background, box.h * 0.5f, 0,
                    g_theme.background);
    ui_badge(app, box, label, g_theme.accent, true);
}

void agent_disk_changed(App *app, OpenDoc *od, const Rope *before) {
    Agent *a = app->agent;
    if (!a || !a->wrote_path[0] || !od->path || strcmp(od->path, a->wrote_path)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str was = rope_to_str(before, scratch.arena),
        now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    FollowSpan span = follow_span(was, now);
    if (span.start != was.len || span.start != now.len) {
        mark_place(app, od, (u32)span.start, (u32)span.new_end, MARK_ON_DISK);
        if (a->wrote_follow && a->following) follow_to(app, od, true, (u32)span.start);
    }
    scratch_end(scratch);
}

// The agent is at a file (ToolEnv.visit). An external agent that writes on disk by itself
// says which file it changes: what changes there while it works is marked as its doing, now
// if the file was written already, or when Wye sees it change. When it is followed, the file
// comes to the front at that line, and what it reads is marked. A file that is not text is
// left alone. A folder where it runs a command only says where the thread works.
static void visit(void *user, const char *abs, u32 line, u32 lines, ToolVisit how) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    where_seen(app, ctx->id, abs);
    if (how == TOOL_VISIT_RUN) return;
    bool follow = followed(a, ctx);
    abs = own_name(app, abs);
    OpenDoc *od = app_find_doc(app, abs);
    if (how == TOOL_VISIT_WRITE || how == TOOL_VISIT_WROTE) {
        snprintf(a->wrote_path, sizeof a->wrote_path, "%s", abs);
        a->wrote_follow = follow;
        u64 marked = od ? od->agent_ns : 0;
        // Marked and gone to by agent_disk_changed, at what changed.
        if (od && app_follow_disk(app, od) && od->agent_ns != marked) return;
    }
    if (!follow) return;
    bool loaded = false;
    if (!od) {
        loaded = true;
        FileInfo info = os_file_info(abs);
        if (!info.exists || info.is_dir) return;
        od = app_load_doc(app, abs);
        if (od && od->doc->lossy) {
            app_drop_doc(app, od);
            return;
        }
    }
    if (!od || od->doc->lossy || od->multi || od->title) return;
    const Rope *text = buf_text(od->doc->buf);
    u32 at = follow_line_offset(text, line);
    if (how == TOOL_VISIT_READ) {
        u32 from = MAX(line, 1);
        u32 end = lines && from + lines <= rope_line_count(text)
                      ? follow_line_offset(text, from + lines)
                      : rope_len(text);
        mark_place(app, od, at, end, MARK_READ);
    } else if (how == TOOL_VISIT_WROTE && loaded) {
        // Not open until it was written: a file the agent has just made, all of it its own.
        mark_place(app, od, 0, rope_len(text), MARK_ON_DISK);
    }
    follow_to(app, od, true, at);
}

// The document of a file an agent changes, opened or made, and its record, which keeps the
// text from before the first change. NULL, and why, when it cannot be.
static Change *change_open(ThreadCtx *ctx, const char *abs, bool may_create, OpenDoc **out,
                           const char **why) {
    App *app = ctx->app;
    Agent *a = app->agent;
    OpenDoc *od = app_find_doc(app, abs);
    bool created = false;
    *why = NULL;
    where_seen(app, ctx->id, abs);
    if (!od && os_file_info(abs).exists) {
        od = app_load_doc(app, abs);
    } else if (!od && may_create) {
        Document *doc = doc_new(1);
        doc->path = strdup(abs);
        od = app_adopt_doc(app, doc);
        od->missing = true; // not on disk until it is saved
        created = true;
    } else if (!od) {
        *why = "there is no such file";
        return NULL;
    }
    if (!od)
        *why = "this file cannot be opened as text";
    else if (od->doc->lossy || od->multi || od->title)
        *why = "this file is not UTF-8 text";
    if (*why) return NULL;
    Change *c = change_for(a, abs);
    if (!c) {
        ArenaMark scratch = scratch_begin(NULL);
        Change n = {
            strdup(abs),
            strdup(str_cstr(scratch.arena, rope_to_str(buf_text(od->doc->buf), scratch.arena))),
            created,
            false,
            NULL,
            {0}};
        scratch_end(scratch);
        memcpy(n.thread, ctx->id, sizeof n.thread);
        array_push(&a->changes, n);
        c = &array_last(&a->changes);
    }
    // What the file is before this change, for the thread's checkpoints.
    if (ctx->id[0]) {
        ArenaMark scratch = scratch_begin(NULL);
        Str now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
        agent_checkpoint_touch(app, ctx->id, abs, !created, now, c->deleting, c->to);
        scratch_end(scratch);
    }
    show_in_background(app, od);
    *out = od;
    a->review_stale = true;
    app->dirty = true;
    return c;
}

static const char *propose(void *user, const char *abs, Str text) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    if (!utf8_valid(text) || memchr(text.ptr ? text.ptr : "", 0, text.len))
        return "the new text is not valid UTF-8";
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(app, abs), true, &od, &why);
    if (!c) return why;
    c->deleting = false; // written again: it stays
    ArenaMark scratch = scratch_begin(NULL);
    u32 at, end;
    if (set_text(app, od, text_normalize_newlines(scratch.arena, text), &at, &end)) {
        mark_written(app, od, at, end);
        if (followed(app->agent, ctx)) follow_to(app, od, true, at);
    }
    scratch_end(scratch);
    return NULL;
}

const char *agent_propose_file(App *app, const char *abs, Str text) {
    if (!app->agent) return "the agent is not running";
    return propose(&app->agent->ctx, abs, text);
}

static const char *propose_delete(void *user, const char *abs) {
    ThreadCtx *ctx = user;
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(ctx->app, abs), false, &od, &why);
    if (!c) return why;
    if (c->deleting) return "this file is proposed for deletion already";
    c->deleting = true;
    free(c->to); // the new name of a file that goes is no more
    c->to = NULL;
    if (followed(ctx->app->agent, ctx)) follow_to(ctx->app, od, false, 0);
    return NULL;
}

static const char *propose_rename(void *user, const char *from, const char *to) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    if (app_find_doc(app, to) || change_to(app->agent, to))
        return "there is already a file at new_path";
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(app, from), false, &od, &why);
    if (!c) return why;
    if (c->deleting) return "this file is proposed for deletion";
    // A second rename replaces the first: the file moves once, from where it is on disk.
    free(c->to);
    c->to = strdup(to);
    if (followed(app->agent, ctx)) follow_to(app, od, false, 0);
    return NULL;
}

// --- settings --------------------------------------------------------------------------------

static void free_words(char **words) {
    for (char **w = words; w && *w; w++) free(*w);
    free(words);
}

// ["program", "argument"...] as an argv; NULL when it is not one.
static char **words_of(const JsonValue *v) {
    if (!v || v->type != JSON_ARRAY || !v->item_count || v->item_count > 64) return NULL;
    char **out = calloc(v->item_count + 1, sizeof *out);
    ASSERT(out);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (v->items[i]->type != JSON_STRING || memchr(s.ptr ? s.ptr : "", 0, s.len) ||
            (i == 0 && !s.len)) {
            free_words(out);
            return NULL;
        }
        out[i] = strndup(s.ptr ? s.ptr : "", s.len);
    }
    return out;
}

// { "NAME": "value" } as NAME=value. A value "$OTHER" is taken from Wye's own
// environment, so that a secret need not be written in the settings.
static char **env_of(const JsonValue *v) {
    u32 count = v && v->type == JSON_OBJECT ? MIN(v->member_count, 64) : 0;
    char **out = calloc(count + 1, sizeof *out);
    ASSERT(out);
    u32 n = 0;
    for (u32 i = 0; i < count; i++) {
        Str key = v->members[i].key, value = json_str(v->members[i].value, S(""));
        if (!key.len || memchr(key.ptr, '=', key.len) || memchr(key.ptr, 0, key.len) ||
            memchr(value.ptr ? value.ptr : "", 0, value.len))
            continue;
        ArenaMark scratch = scratch_begin(NULL);
        const char *text = str_cstr(scratch.arena, value);
        if (text[0] == '$') text = getenv(text + 1);
        if (text) {
            Str line = str_fmt(scratch.arena, "%.*s=%s", STR_ARG(key), text);
            out[n++] = strndup(line.ptr, line.len);
        }
        scratch_end(scratch);
    }
    return out;
}

static char *written(const JsonValue *v) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    if (v)
        json_write_value(&w, v);
    else
        json_write_null(&w);
    array_push(&out, 0);
    return (char *)out.items;
}

static void end_thread(App *app) {
    Agent *a = app->agent;
    ai_agent_free(a->thread);
    a->thread = NULL;
    if (a->thread_config) {
        ai_config_free(a->thread_config);
        free(a->thread_config);
        a->thread_config = NULL;
    }
    acp_stop(a->acp);
    a->acp = NULL;
    a->asked = 0;
    a->asked_ai = 0;
    if (a->asking && app->win->picker.open) picker_close(app);
    a->asking = false;
    a->scroll = 0;
    a->follow = true;
    a->rows_of = NULL;
    array_clear(&a->rows);
    a->selected = a->selecting = false;
}

static void attachments_free(Attachments *list) {
    for (usize i = 0; i < list->len; i++) {
        free(list->items[i].name);
        free(list->items[i].block);
        free(list->items[i].data);
    }
    array_free(list);
}

// The field of a thread set aside.
static void slot_free_input(Slot *s) {
    editor_free(s->input);
    buf_free(s->input_buf);
    s->input = NULL;
    s->input_buf = NULL;
    attachments_free(&s->attached);
    s->attached_bytes = 0;
}

static void meta_free(ThreadMeta *m);

static void slot_free(Slot *s) {
    slot_free_input(s);
    ai_agent_free(s->thread);
    s->thread = NULL;
    if (s->thread_config) {
        ai_config_free(s->thread_config);
        free(s->thread_config);
        s->thread_config = NULL;
    }
    acp_stop(s->acp);
    s->acp = NULL;
    meta_free(&s->meta); // after the agents, which use what it holds
}

static void stop_servers(App *app) {
    Agent *a = app->agent;
    if (a->thread) ai_agent_stop(a->thread); // a call of theirs may be under way
    if (a->thread) ai_agent_set_mcp(a->thread, a->servers, 0);
    for (u32 i = 0; i < a->slots.len; i++) {
        if (i == a->current || !a->slots.items[i].thread) continue;
        ai_agent_stop(a->slots.items[i].thread);
        ai_agent_set_mcp(a->slots.items[i].thread, a->servers, 0);
    }
    for (u32 i = 0; i < a->server_count; i++) {
        if (a->apps) mcp_apps_forget_server(a->apps, a->servers[i]);
        mcp_stop(a->servers[i]);
    }
    a->server_count = 0;
    free(a->servers);
    a->servers = NULL;
    free(a->signin_opened);
    a->signin_opened = NULL;
}

// A value of the settings that may be "$NAME", read from Wye's own environment; NULL when that
// variable is not set (in arena).
static const char *setting_secret(Arena *arena, const JsonValue *v) {
    Str s = json_str(v, S(""));
    if (!s.len || memchr(s.ptr, 0, s.len)) return NULL;
    const char *text = str_cstr(arena, s);
    return text[0] == '$' ? getenv(text + 1) : text;
}

// One server of "mcp_servers": a program ("command") or an address ("url").
static McpServer *start_server(App *app, Str key, const JsonValue *v, bool apps, Arena *arena) {
    McpConfig cfg = {.name = str_cstr(arena, key),
                     .apps = apps && json_bool(json_get(v, "apps"), true)};
    bool ok;
    cfg.permission = mcp_permission_parse(json_str(json_get(v, "permission"), S("ask")), &ok);
    if (!ok)
        app_set_status(app, "mcp_servers.%s.permission: \"ask\", \"allow\" or \"deny\"", cfg.name);
    const JsonValue *tools = json_get(v, "tools");
    u32 rules = tools && tools->type == JSON_OBJECT ? MIN(tools->member_count, 512) : 0;
    McpToolRule *rule = arena_alloc_n(arena, McpToolRule, rules + 1);
    for (u32 i = 0; i < rules; i++) {
        McpPermission perm = mcp_permission_parse(json_str(tools->members[i].value, S("")), &ok);
        if (!ok) {
            app_set_status(app, "mcp_servers.%s.tools.%.*s: \"ask\", \"allow\" or \"deny\"",
                           cfg.name, STR_ARG(tools->members[i].key));
            continue;
        }
        rule[cfg.rule_count++] = (McpToolRule){str_cstr(arena, tools->members[i].key), perm};
    }
    cfg.rules = rule;
    Str url = json_str(json_get(v, "url"), S(""));
    if (url.len) {
        cfg.url = str_cstr(arena, url);
        const JsonValue *headers = json_get(v, "headers");
        u32 count = headers && headers->type == JSON_OBJECT ? MIN(headers->member_count, 32) : 0;
        HttpHeader *h = arena_alloc_n(arena, HttpHeader, count + 1);
        for (u32 i = 0; i < count; i++) {
            const char *value = setting_secret(arena, headers->members[i].value);
            if (value)
                h[cfg.header_count++] = (HttpHeader){headers->members[i].key, str_from_cstr(value)};
        }
        cfg.headers = h;
        const JsonValue *oauth = json_get(v, "oauth");
        const char *client_id = setting_secret(arena, json_get(oauth, "client_id"));
        const char *secret = setting_secret(arena, json_get(oauth, "client_secret"));
        cfg.client_id = client_id ? client_id : "";
        cfg.client_secret = secret ? secret : "";
        cfg.scope = str_cstr(arena, json_str(json_get(oauth, "scope"), S("")));
        i64 port = json_int(json_get(oauth, "callback_port"), 0);
        cfg.callback_port = port > 0 && port < 65536 ? (u16)port : 0;
        cfg.auth_dir =
            str_cstr(arena, str_fmt(arena, "%.*s/mcp-auth", STR_ARG(config_data_dir(arena))));
        return mcp_open(&cfg, wake, app);
    }
    char **argv = words_of(json_get(v, "command")), **env = env_of(json_get(v, "env"));
    if (!argv) {
        app_set_status(app,
                       "mcp_servers.%s: \"command\" must be a list of words, or \"url\" an address",
                       cfg.name);
        free_words(env);
        return NULL;
    }
    cfg.argv = argv;
    cfg.env = env;
    cfg.cwd = app->no_project ? NULL : app->root;
    McpServer *server = mcp_open(&cfg, wake, app);
    free_words(argv);
    free_words(env);
    return server;
}

static void free_externals(Agent *a) {
    for (u32 i = 0; i < a->externals.len; i++) {
        free_words(a->externals.items[i].argv);
        free_words(a->externals.items[i].env);
        if (a->externals.items[i].installer) install_free(a->externals.items[i].installer);
    }
    a->externals.len = 0;
}

// Where the projects' allow rules are kept: in the configuration folder, never in the project,
// which an agent can write.
static char *rules_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/command_rules.json", STR_ARG(config_dir(arena))));
}

// The person chose to always run commands that start as this one does, in this project.
static void keep_rule(App *app, Str rule) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str why = S("");
    if (app->no_project || !cmdrules_save_project(scratch.arena, rules_file(scratch.arena),
                                                  str_from_cstr(app->root), rule, &why)) {
        app_set_status(app, "the rule is not kept: %.*s", STR_ARG(why));
    } else {
        cmdrules_add(&a->command_rules, false, rule);
        app_set_status(app,
                       "commands starting with \"%.*s\" now run without asking in this "
                       "project",
                       STR_ARG(rule));
    }
    scratch_end(scratch);
}

void agent_configure(App *app, const JsonValue *settings) {
    Agent *a = app->agent;
    ai_config_load(&a->config, json_get(settings, "ai"));
    if (a->model[0]) snprintf(a->config.model, sizeof a->config.model, "%s", a->model);
    a->keep_threads = json_bool(json_path(settings, "ai.keep_threads"), true);
    a->project_rules = json_bool(json_path(settings, "ai.project_rules"), true);
    // Turning ai.follow on starts following; turning it off leaves what the person chose.
    bool follow = json_bool(json_path(settings, "ai.follow"), false);
    if (follow && !a->follow_always) a->following = true;
    a->follow_always = follow;
    a->tint_ns = (u64)CLAMP(json_int(json_path(settings, "ai.change_highlight_ms"), TINT_MS), 0,
                            TINT_MAX_MS) *
                 1000000;
    a->rules_ns = 0; // named again
    ToolMode mode = TOOL_MODE_ASK;
    if (!tool_mode_parse(json_str(json_path(settings, "ai.permission_mode"), S("ask")), &mode))
        app_set_status(app, "ai.permission_mode is \"ask\", \"auto\" or \"plan\"");
    a->default_mode = (u8)mode;
    a->command_network = json_bool(json_path(settings, "ai.command_network"), false);
    a->max_delegates = (u32)CLAMP(
        json_int(json_path(settings, "ai.max_delegates"), AGENT_DELEGATES), 0, AGENT_DELEGATES_MAX);
    a->command_timeout =
        (u32)CLAMP(json_int(json_path(settings, "ai.command_timeout"), TOOL_COMMAND_TIMEOUT), 1,
                   TOOL_COMMAND_TIMEOUT);
    cmdrules_clear(&a->command_rules);
    u32 bad =
        cmdrules_add_json(&a->command_rules, false, json_path(settings, "ai.allowed_commands")) +
        cmdrules_add_json(&a->command_rules, true, json_path(settings, "ai.denied_commands"));
    if (bad)
        app_set_status(app,
                       "ai.allowed_commands and ai.denied_commands are lists of words, such "
                       "as \"make test\": %u left out",
                       bad);
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        if (!cmdrules_load_project(&a->command_rules, rules_file(scratch.arena),
                                   str_from_cstr(app->root)))
            app_set_status(app, "%s is not a JSON object of folders and lists of commands",
                           rules_file(scratch.arena));
        scratch_end(scratch);
    }
    a->env.command_rules = &a->command_rules;
    a->trusted = !app->no_project && config_is_trusted(str_from_cstr(app->root));
    free_words(a->notify_command);
    a->notify_command = words_of(json_path(settings, "ai.notify_command"));
    a->completions = json_bool(json_get(settings, "inline_completions"), true);

    // MCP servers: programs and addresses of the person's choosing, from their own settings.
    a->env.images = &a->config;
    if (!a->apps) a->apps = mcp_apps_new(wake, app);
    const JsonValue *servers = json_get(settings, "mcp_servers");
    // The setting of the views is part of what the servers are started with.
    a->open_apps = a->config.mcp_apps == AI_MCP_APPS_OPEN;
    char *config;
    {
        ByteBuf both = {0};
        JsonWriter w = json_writer(&both);
        json_begin_array(&w);
        json_write_int(&w, a->config.mcp_apps);
        if (servers) json_write_value(&w, servers);
        json_end_array(&w);
        array_push(&both, 0);
        config = (char *)both.items;
    }
    if (!a->server_config || strcmp(config, a->server_config) != 0) {
        stop_servers(app);
        u32 count = servers && servers->type == JSON_OBJECT ? servers->member_count : 0;
        a->servers = calloc(count + 1, sizeof *a->servers);
        a->signin_opened = calloc(count + 1, sizeof *a->signin_opened);
        ASSERT(a->servers && a->signin_opened);
        for (u32 i = 0; i < count; i++) {
            ArenaMark scratch = scratch_begin(NULL);
            McpServer *server =
                start_server(app, servers->members[i].key, servers->members[i].value,
                             a->config.mcp_apps != AI_MCP_APPS_OFF, scratch.arena);
            if (server) a->servers[a->server_count++] = server;
            scratch_end(scratch);
        }
        if (a->thread) ai_agent_set_mcp(a->thread, a->servers, a->server_count);
        for (u32 i = 0; i < a->slots.len; i++)
            if (i != a->current && a->slots.items[i].thread)
                ai_agent_set_mcp(a->slots.items[i].thread, a->servers, a->server_count);
    }
    free(a->server_config);
    a->server_config = config;

    // External agents.
    const JsonValue *agents = json_get(settings, "agents");
    config = written(agents);
    if (!a->external_config || strcmp(config, a->external_config) != 0) {
        if (a->chosen >= 0) {
            end_thread(app);
            a->chosen = -1;
        }
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot *s = &a->slots.items[i];
            if (i == a->current || s->chosen < 0) continue;
            acp_stop(s->acp);
            s->acp = NULL;
            s->chosen = -1;
        }
        free_externals(a);
        for (u32 i = 0; agents && agents->type == JSON_OBJECT && i < agents->member_count; i++) {
            const JsonValue *v = agents->members[i].value;
            External e = {.argv = words_of(json_get(v, "command"))};
            Str name = agents->members[i].key;
            if (!e.argv || !name.len) {
                free_words(e.argv);
                continue;
            }
            e.env = env_of(json_get(v, "env"));
            snprintf(e.name, sizeof e.name, "%.*s", (int)MIN(name.len, sizeof e.name - 1),
                     name.ptr);
            // The adapter published under that name is frozen with the models of its day.
            for (char **w = e.argv; *w; w++)
                if (strstr(*w, "/claude-code-acp"))
                    app_set_status(app,
                                   "agents.%s runs the old claude-code-acp adapter, "
                                   "whose models are out of date: remove it and choose "
                                   "Claude Agent",
                                   e.name);
            array_push(&a->externals, e);
        }
        // Claude Agent, unless the settings define one of that name.
        bool named = false;
        for (u32 i = 0; i < a->externals.len; i++)
            named |= !strcmp(a->externals.items[i].name, BUILTIN_CLAUDE);
        if (!named) {
            External e = {.builtin = true};
            snprintf(e.name, sizeof e.name, "%s", BUILTIN_CLAUDE);
            array_push(&a->externals, e);
        }
    }
    free(a->external_config);
    a->external_config = config;
    app->dirty = true;
}

// An empty field, for a thread that has none yet.
static void input_open(App *app, Agent *a) {
    a->input_buf = buf_new(1, S(""));
    a->input = editor_new(a->input_buf);
    eview_init(app, &a->input_view, a->input);
    a->input_view.plain = a->input_view.wrap = true;
}

void agent_init(App *app) {
    Agent *a = calloc(1, sizeof *a);
    ASSERT(a);
    a->hovered = -1;
    app->agent = a;
    ai_config_load(&a->config, NULL);
    a->completions = true;
    a->chosen = -1;
    a->follow = true;
    array_push(&a->slots, (Slot){0});
    meta_new(&a->meta);
    a->keep_threads = true;
    a->project_rules = true;
    a->command_timeout = TOOL_COMMAND_TIMEOUT;
    a->max_delegates = AGENT_DELEGATES;
    a->sandbox = command_sandbox_available();
    a->trusted = !app->no_project && config_is_trusted(str_from_cstr(app->root));
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        a->threads_dir = strdup(
            str_cstr(scratch.arena, config_threads_dir(scratch.arena, str_from_cstr(app->root))));
        scratch_end(scratch);
    }
    a->ctx.app = app;
    a->env = (ToolEnv){.root = app->root,
                       .pool = app->pool,
                       .project = app->project,
                       .user = &a->ctx,
                       .open_text = open_text,
                       .propose = propose,
                       .propose_delete = propose_delete,
                       .propose_rename = propose_rename,
                       .open_texts = open_texts,
                       .visit = visit};
    a->tint_ns = (u64)TINT_MS * 1000000;
    input_open(app, a);
}

static void attached_remove(Agent *a, usize index) {
    Attachment *at = &a->attached.items[index];
    a->attached_bytes -= strlen(at->block);
    free(at->name);
    free(at->block);
    free(at->data);
    free(at->path);
    array_remove(&a->attached, index);
}

static void clear_attached(Agent *a) {
    while (a->attached.len) attached_remove(a, a->attached.len - 1);
}

static void attached_add(Agent *a, Str name, Str block) {
    Attachment at = {.name = strndup(name.ptr, name.len), .block = strndup(block.ptr, block.len)};
    ASSERT(at.name && at.block);
    array_push(&a->attached, at);
    a->attached_bytes += block.len;
}

static void copied_forget(Agent *a) {
    free(a->copied_text);
    free(a->copied_name);
    free(a->copied_block);
    free(a->copied_path);
    a->copied_text = a->copied_name = a->copied_block = a->copied_path = NULL;
}

// Where the attachment added last comes from.
static void attached_place(Agent *a, const char *path, u32 first, u32 last) {
    Attachment *at = &array_last(&a->attached);
    at->path = path ? strdup(path) : NULL;
    at->first = first;
    at->last = last;
}

const AiConfig *agent_config(App *app) {
    return app->agent ? &app->agent->config : NULL;
}

void agent_attach_text(App *app, Str name, Str block) {
    Agent *a = app->agent;
    if (!a) return;
    attached_add(a, name, block);
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app->dirty = true;
}

bool agent_trusted(App *app) {
    return app->agent && app->agent->trusted;
}

void agent_shutdown(App *app) {
    Agent *a = app->agent;
    if (!a) return;
    if (a->ghost.call) model_call_free(a->ghost.call);
    free(a->ghost.text);
    for (u32 k = 0; k < a->slots.len; k++) save_slot(app, k, false);
    end_thread(app);
    meta_free(&a->meta);
    array_free(&a->listed);
    free(a->threads_dir);
    free_words(a->notify_command);
    cmdrules_free(&a->command_rules);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current) slot_free(&a->slots.items[i]);
    stop_servers(app);
    free_externals(a);
    array_free(&a->externals);
    free(a->server_config);
    free(a->external_config);
    while (a->changes.len) change_remove(a, a->changes.len - 1);
    array_free(&a->changes);
    array_free(&a->rows);
    array_free(&a->laid);
    if (a->rows_arena) arena_free(a->rows_arena);
    array_free(&a->slots);
    // After the threads, whose calls under way give their delegations up as they go.
    while (a->delegations.len) delegation_remove(a, a->delegations.len - 1);
    array_free(&a->delegations);
    array_free(&a->watch);
    array_free(&a->watched);
    array_free(&a->slot_tabs);
    clear_attached(a);
    array_free(&a->attached);
    array_free(&a->logins);
    copied_forget(a);
    editor_free(a->input);
    buf_free(a->input_buf);
    mcp_apps_free(a->apps); // after the threads, which forget their apps
    ai_config_free(&a->config);
    free(a);
    app->agent = NULL;
}

// --- the conversation -----------------------------------------------------------------------

static Transcript *transcript(Agent *a) {
    // A thread from an earlier run shows what it had until its agent starts.
    if (a->chosen >= 0)
        return a->acp                      ? acp_transcript(a->acp)
               : a->meta.history.notes.len ? &a->meta.history
                                           : NULL;
    return a->thread ? ai_agent_transcript(a->thread) : NULL;
}

static bool busy(const Agent *a) {
    if (a->chosen >= 0) return a->acp && acp_state(a->acp) == ACP_WORKING;
    return a->thread && ai_agent_busy(a->thread);
}

// The messages waiting in the thread shown, or NULL when it has not begun.
static MessageQueue *waiting(Agent *a) {
    if (a->chosen >= 0) return a->acp ? acp_queue(a->acp) : &a->meta.held;
    return a->thread ? ai_agent_queue(a->thread) : NULL;
}

static u32 waiting_count(Agent *a) {
    MessageQueue *q = waiting(a);
    return q ? (u32)q->items.len : 0;
}

static const char *agent_name(const Agent *a) {
    return a->chosen >= 0       ? a->externals.items[a->chosen].name
           : a->config.model[0] ? a->config.model
                                : "no model";
}

static const char *installing(const Agent *a);

// --- threads -----------------------------------------------------------------------------------

// The thread shown, as a slot.
static Slot live(const Agent *a) {
    Slot s = {.chosen = a->chosen,
              .thread = a->thread,
              .thread_config = a->thread_config,
              .acp = a->acp,
              .scroll = a->scroll,
              .follow = a->follow,
              .editing = a->editing,
              .meta = a->meta};
    snprintf(s.model, sizeof s.model, "%s", a->model);
    snprintf(s.config_model, sizeof s.config_model, "%s", a->config.model);
    snprintf(s.name, sizeof s.name, "%s", a->thread_name);
    return s;
}

static Slot slot_at(const Agent *a, u32 k) {
    return k == a->current ? live(a) : a->slots.items[k];
}

static const Transcript *slot_transcript(const Slot *s) {
    if (s->chosen >= 0)
        return s->acp                      ? acp_transcript(s->acp)
               : s->meta.history.notes.len ? &s->meta.history
                                           : NULL;
    return s->thread ? ai_agent_transcript(s->thread) : NULL;
}

usize agent_memory(App *app) {
    Agent *a = app->agent;
    if (!a) return 0;
    usize n = sizeof *a + (a->rows_arena ? arena_used(a->rows_arena) : 0) +
              a->rows.cap * sizeof *a->rows.items + a->laid.cap * sizeof *a->laid.items;
    if (!a->slots.len) {
        const Transcript *t = transcript(a);
        return n + (t ? transcript_memory(t) : 0);
    }
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = slot_at(a, k);
        const Transcript *t = slot_transcript(&s);
        n += sizeof s + (t ? transcript_memory(t) : 0);
    }
    return n;
}

static bool slot_busy(const Slot *s) {
    if (s->chosen >= 0) return s->acp && acp_state(s->acp) == ACP_WORKING;
    return s->thread && ai_agent_busy(s->thread);
}

static bool slot_asking(const Slot *s) {
    if (s->chosen < 0) return s->thread && ai_agent_question(s->thread)->request;
    const AcpQuestion *q = s->acp ? acp_question(s->acp) : NULL;
    return q && q->request;
}

// What a thread is called: the start of its first message, or what it talks to.
// The same as the list of closed threads gives it (thread_title).
static void slot_title(const Slot *s, char *out, usize cap) {
    thread_title(str_from_cstr(s->name), slot_transcript(s), out, cap);
}

// What a thread is doing, as its marks show it. A thread that asks is also at
// work; the question is what the person has to see.
static AgentActivity slot_activity(const Slot *s) {
    return slot_asking(s) ? AGENT_ASKING : slot_busy(s) ? AGENT_WORKING : AGENT_IDLE;
}

// --- threads kept on disk ------------------------------------------------------------------------

static void slot_load(App *app, u32 k);
static void slot_switch(App *app, u32 k);
static void slot_close(App *app, u32 k);
static void input_drop(Agent *a);
static void input_stash(Agent *a, Slot *s);

static void meta_new(ThreadMeta *m) {
    *m = (ThreadMeta){0};
    thread_new_id(m->id, sizeof m->id);
    m->created = m->active = (i64)time(NULL);
}

static void meta_free(ThreadMeta *m) {
    agent_plan_free(&m->plan);
    free(m->start_prompt);
    m->start_prompt = NULL;
    transcript_clear(&m->history);
    queue_clear(&m->held);
    if (m->env) {
        free(m->env->user);
        if (m->root[0]) free((char *)m->env->root);
        free(m->env);
        m->env = NULL;
    }
    if (m->web) {
        web_thread_free(m->web->thread);
        free(m->web);
        m->web = NULL;
    }
    project_snapshot_free(m->project);
    project_snapshot_free(m->next_project);
    m->project = m->next_project = NULL;
    if (m->git_arena) arena_free(m->git_arena);
    m->git_arena = NULL;
    m->git_for[0] = 0;
}

static void env_apply(App *app, ThreadMeta *m);

// WYE_DATA_DIR/browser/<thread>: the profile, downloads, pictures and recordings of a thread's
// browser. False when the name does not fit.
static bool thread_browser_dir(const ThreadMeta *m, char *out, usize cap) {
    ArenaMark scratch = scratch_begin(NULL);
    Str data = config_data_dir(scratch.arena);
    int n = snprintf(out, cap, "%.*s/browser/%s", STR_ARG(data), m->id);
    scratch_end(scratch);
    return n > 0 && (usize)n < cap && thread_id_valid(str_from_cstr(m->id));
}

// What the thread's tools see. Made on first use: the project's folder and files, or those of
// the thread's worktree.
static ToolEnv *meta_env(App *app, ThreadMeta *m) {
    Agent *a = app->agent;
    if (!m->env) {
        m->env = malloc(sizeof *m->env);
        ASSERT(m->env);
        *m->env = a->env;
        ThreadCtx *ctx = calloc(1, sizeof *ctx);
        ASSERT(ctx);
        ctx->app = app;
        memcpy(ctx->id, m->id, sizeof ctx->id);
        m->env->user = ctx;
        if (m->root[0]) {
            m->env->root = strdup(m->root);
            ASSERT(m->env->root);
            m->env->project = m->project;
        }
        // With the folder of its browser, whose name the environment points at.
        ThreadWeb *web = calloc(1, sizeof *web);
        ASSERT(web);
        m->web = &web->env;
        m->web->thread = web_thread_new();
        m->env->web = m->web;
        env_apply(app, m);
    }
    return m->env;
}

static ThreadMeta *meta_at(Agent *a, u32 k) {
    return k == a->current ? &a->meta : &a->slots.items[k].meta;
}

// The thread's permission mode: its own, or the settings' default.
static ToolMode thread_mode(App *app, const ThreadMeta *m) {
    ToolMode mode;
    if (m->mode[0] && tool_mode_parse(str_from_cstr(m->mode), &mode)) return mode;
    return (ToolMode)app->agent->default_mode;
}

static const char *mode_label(App *app, const ThreadMeta *m) {
    ToolMode mode = thread_mode(app, m);
    if (mode == TOOL_MODE_PLAN) return "Plan";
    if (!app->agent->trusted) return "No commands";
    return mode == TOOL_MODE_AUTO ? "Auto commands" : "Ask before commands";
}

// --- where a thread works ------------------------------------------------------------------

typedef enum WhereKind {
    WHERE_PROJECT, // the project's folder
    WHERE_OWN,     // the worktree Wye made for it
    WHERE_SEEN,    // a worktree its agent made by itself
} WhereKind;

// Where a thread works, as the person is told: the branch checked out there (empty when the
// project is not a repository) and the folder.
static WhereKind thread_where(App *app, const ThreadMeta *m, char *branch, usize cap,
                              const char **folder) {
    if (m->seen[0]) {
        snprintf(branch, cap, "%s", m->seen_branch);
        *folder = m->seen;
        return WHERE_SEEN;
    }
    if (m->root[0]) {
        snprintf(branch, cap, "%s", m->branch);
        *folder = m->worktree[0] ? m->worktree : m->root;
        return WHERE_OWN;
    }
    // The project's folder: its branch only when git is looking at that folder.
    const GitStatus *g = &app->git.status;
    if (app->git.repo && git_on_project(app) && g->branch.len)
        snprintf(branch, cap, "%.*s", (int)MIN(g->branch.len, cap - 1), g->branch.ptr);
    else
        branch[0] = 0;
    *folder = app->root;
    return WHERE_PROJECT;
}

// The same in a sentence: "On screen-recording, in a worktree its agent made:
// .claude/worktrees/screen-recording". A folder inside the project is named from its top.
static void where_text(App *app, const ThreadMeta *m, char *out, usize cap) {
    char branch[160];
    const char *folder;
    WhereKind kind = thread_where(app, m, branch, sizeof branch, &folder);
    usize root_len = app->root ? strlen(app->root) : 0;
    if (root_len && !strncmp(folder, app->root, root_len) && folder[root_len] == '/')
        folder += root_len + 1;
    int n = branch[0] ? snprintf(out, cap, "On %s, in ", branch) : snprintf(out, cap, "In ");
    if (n < 0 || (usize)n >= cap) return;
    snprintf(out + n, cap - (usize)n, "%s%s",
             kind == WHERE_SEEN  ? "a worktree its agent made: "
             : kind == WHERE_OWN ? "its worktree: "
                                 : "the project's folder",
             kind == WHERE_PROJECT ? "" : folder);
}

// The thread whose id this is, wherever it is kept.
static ThreadMeta *meta_of_id(Agent *a, const char *id) {
    if (!id[0]) return NULL;
    if (!strcmp(a->meta.id, id)) return &a->meta;
    for (u32 k = 0; k < a->slots.len; k++)
        if (!strcmp(meta_at(a, k)->id, id)) return meta_at(a, k);
    return NULL;
}

// The git folder the worktrees of the project's repository share; "" when there is none.
// Before git has said where the repository's top is (threads are opened again at the start),
// the project's folder is taken for it, and nothing is kept.
static const char *repo_common(App *app) {
    Agent *a = app->agent;
    if (a->common_read) return a->common;
    ArenaMark scratch = scratch_begin(NULL);
    Str common = S("");
    bool known = app->git.repo && git_on_project(app);
    if (!worktree_common_dir(scratch.arena, known ? app->git.top : app->root, &common) ||
        common.len >= sizeof a->common)
        common = S("");
    snprintf(a->common, sizeof a->common, "%.*s", STR_ARG(common));
    a->common_read = known;
    scratch_end(scratch);
    return a->common;
}

// Where the agent of thread `id` is at a file, or at a folder where it runs a command. One in
// another worktree of the repository than the thread's own folder (one the agent made by
// itself, with git) says the thread works there now, on the branch checked out there; one of
// its own folder that it is back. One in neither, outside the repository, changes nothing.
static void where_seen(App *app, const char *id, const char *abs) {
    ThreadMeta *m = meta_of_id(app->agent, id);
    const char *common = repo_common(app);
    if (!m || !common[0] || !abs) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str top, branch;
    char own[PATH_MAX];
    bool has_own = m->worktree[0] && realpath(m->worktree, own);
    // Git may be looking at a folder added to the project; the agent works in the project's.
    Str repo = str_from_cstr(git_on_project(app) ? app->git.top : app->root);
    Str path = str_from_cstr(abs);
    // The repository's folder itself is where a command that goes back with `cd` is.
    bool in_repo = str_starts_with(path, repo) && (path.len == repo.len || abs[repo.len] == '/');
    if (worktree_containing(scratch.arena, abs, common, &top, &branch)) {
        if (has_own && str_eq(top, str_from_cstr(own))) {
            m->seen[0] = m->seen_branch[0] = 0;
        } else if (top.len < sizeof m->seen && branch.len < sizeof m->seen_branch) {
            snprintf(m->seen, sizeof m->seen, "%.*s", STR_ARG(top));
            snprintf(m->seen_branch, sizeof m->seen_branch, "%.*s", STR_ARG(branch));
        }
    } else if (in_repo && !has_own) {
        m->seen[0] = m->seen_branch[0] = 0;
    }
    scratch_end(scratch);
    app->dirty = true;
}

// A thread from an earlier run: the worktree its agent was last seen in, if it is one still,
// with what is checked out there now. Kept as it was written when the repository cannot be
// found yet.
static void seen_again(App *app, ThreadMeta *m) {
    const char *common = repo_common(app);
    if (!common[0]) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str top, branch;
    if (m->seen[0] && worktree_containing(scratch.arena, m->seen, common, &top, &branch) &&
        str_eq(top, str_from_cstr(m->seen)) && branch.len < sizeof m->seen_branch)
        snprintf(m->seen_branch, sizeof m->seen_branch, "%.*s", STR_ARG(branch));
    else
        m->seen[0] = m->seen_branch[0] = 0;
    scratch_end(scratch);
}

// What the thread's tools may do, from its mode, the folder's trust and the settings.
static void env_apply(App *app, ThreadMeta *m) {
    Agent *a = app->agent;
    if (!m->env) return;
    m->env->mode = (u8)thread_mode(app, m);
    m->env->commands = a->trusted;
    m->env->unconfined = !a->sandbox;
    m->env->network = a->command_network;
    m->env->timeout_ms = a->command_timeout * 1000;
    m->env->rules = a->project_rules;
    m->env->command_rules = &a->command_rules;
    if (m->web) {
        m->web->rules = agent_web_rules(app);
        m->web->search = agent_web_search(app);
        m->web->trusted = a->trusted;
        m->web->wake = wake;
        m->web->wake_user = app;
        // A browser of its own, in a folder named after the thread: none before it has a name.
        ThreadWeb *web = (ThreadWeb *)m->web;
        const char *program =
            agent_web_browser(app, &m->web->browser_width, &m->web->browser_height);
        if (program && m->id[0] &&
            thread_browser_dir(m, web->browser_dir, sizeof web->browser_dir)) {
            m->web->browser = program;
            m->web->browser_dir = web->browser_dir;
        } else {
            m->web->browser = NULL;
        }
        // An external agent is named a server that drives the same browser.
        const char *socket = control_socket(app);
        ArenaMark scratch = scratch_begin(NULL);
        const char *self = process_self(scratch.arena);
        m->web->offer = NULL;
        if (m->web->browser && agent_web_browser_offered_out(app) && socket && self &&
            strlen(self) < sizeof web->self && strlen(socket) < sizeof web->socket) {
            snprintf(web->self, sizeof web->self, "%s", self);
            snprintf(web->socket, sizeof web->socket, "%s", socket);
            const char *offer[] = {web->self, "ctl", "--socket", web->socket, "mcp", m->id, NULL};
            memcpy(web->offer, offer, sizeof offer);
            m->web->offer = web->offer;
        }
        scratch_end(scratch);
    }
    m->env->plan_write = plan_write;
    // A thread that was itself delegated delegates nothing: one level, no chains.
    bool delegates = delegation_offered(app, m);
    m->env->delegate_start = delegates ? delegate_start : NULL;
    m->env->delegate_poll = delegates ? delegate_poll : NULL;
    m->env->delegate_cancel = delegate_cancel; // a call under way can still be given up
    agent_profile_apply(app, m->env);
    // In a worktree its commands may commit on its branch.
    if (strcmp(m->git_for, m->worktree) != 0) {
        if (m->git_arena) arena_free(m->git_arena);
        m->git_arena = NULL;
        m->env->git_open_count = m->env->git_sealed_count = 0;
        snprintf(m->git_for, sizeof m->git_for, "%s", m->worktree);
        char *open[WORKTREE_GIT_OPEN], *sealed[WORKTREE_GIT_SEALED];
        Arena *arena = m->worktree[0] ? arena_new(0) : NULL;
        if (arena &&
            worktree_git_paths(arena, m->worktree, str_from_cstr(m->branch), open, sealed)) {
            m->git_arena = arena;
            for (u32 i = 0; i < WORKTREE_GIT_OPEN; i++) m->env->git_open[i] = open[i];
            for (u32 i = 0; i < WORKTREE_GIT_SEALED; i++) m->env->git_sealed[i] = sealed[i];
            m->env->git_open_count = WORKTREE_GIT_OPEN;
            m->env->git_open_files = WORKTREE_GIT_OPEN_FILES;
            m->env->git_sealed_count = WORKTREE_GIT_SEALED;
        } else if (arena) {
            arena_free(arena);
        }
    }
}

static const MessageQueue *slot_queue(const Slot *s) {
    if (s->chosen >= 0) return s->acp ? acp_queue(s->acp) : &s->meta.held;
    return s->thread ? ai_agent_queue(s->thread) : NULL;
}

// What a thread is doing, as its tab, the list of threads, the icon's count and scripts say.
static ThreadState slot_state(const Slot *s) {
    if (slot_asking(s)) return THREAD_ASKING;
    if (slot_busy(s)) return THREAD_WORKING;
    if (!s->meta.unseen) return THREAD_IDLE;
    const Transcript *t = slot_transcript(s);
    return t && t->notes.len && array_last(&t->notes).kind == NOTE_ERROR ? THREAD_FAILED
                                                                         : THREAD_DONE;
}

static const char *slot_agent_name(const Agent *a, const Slot *s) {
    return s->chosen >= 0 ? a->externals.items[s->chosen].name : "";
}

static Str slot_draft(const Agent *a, u32 k, const Slot *s, Arena *arena) {
    Buffer *b = k == a->current ? a->input_buf : s->input_buf;
    return b ? rope_to_str(buf_text(b), arena) : S("");
}

// Changes whenever something written to the thread's file would.
static u64 slot_signature(const Agent *a, u32 k, Arena *arena) {
    Slot s = slot_at(a, k);
    const Transcript *t = slot_transcript(&s);
    const MessageQueue *q = slot_queue(&s);
    u64 h = hash_u64(t ? t->revision * 2 + 1 : 0) ^ hash_u64(t ? (u64)t->notes.len << 20 : 0);
    h = hash_u64(h ^ (q ? q->revision * 7919 + q->items.len + q->held : 0));
    h ^= str_hash(slot_draft(a, k, &s, arena));
    h ^= hash_u64(str_hash(str_from_cstr(s.name)) + (u64)(s.chosen + 1) * 31 + s.meta.unseen);
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.mode)) + str_hash(str_from_cstr(s.meta.root)));
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.seen)) * 5 +
                  str_hash(str_from_cstr(s.meta.seen_branch)));
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.review)) * 3 +
                  str_hash(str_from_cstr(s.meta.proposals)));
    h ^= str_hash(str_from_cstr(s.config_model));
    h ^= hash_u64(s.meta.plan_revision * 13 + str_hash(str_from_cstr(s.meta.parent)));
    return h | 1; // never 0, which stands for never written
}

// Writes the thread to its file. Nothing is written for a thread that has never had anything
// in it; once written, it is written again whatever it holds.
static void save_slot(App *app, u32 k, bool archived) {
    Agent *a = app->agent;
    ThreadMeta *meta = meta_at(a, k);
    if (!a->threads_dir || !a->keep_threads || !meta->id[0]) return;
    ArenaMark scratch = scratch_begin(NULL);
    Slot s = slot_at(a, k);
    Str draft = slot_draft(a, k, &s, scratch.arena);
    const Transcript *t = slot_transcript(&s);
    const MessageQueue *q = slot_queue(&s);
    bool worth = (t && t->notes.len) || (q && q->items.len) || str_trim(draft).len || s.name[0];
    if (worth || meta->saved) {
        // The record borrows what the thread holds: it is only read, and never freed.
        ThreadRecord r = {0};
        memcpy(r.id, meta->id, sizeof r.id);
        snprintf(r.name, sizeof r.name, "%s", s.name);
        snprintf(r.agent, sizeof r.agent, "%s", slot_agent_name(a, &s));
        if (s.chosen < 0) snprintf(r.model, sizeof r.model, "%s", s.config_model);
        snprintf(r.session, sizeof r.session, "%s",
                 s.acp && acp_session(s.acp)[0] ? acp_session(s.acp) : meta->session);
        memcpy(r.root, meta->root, sizeof r.root);
        memcpy(r.worktree, meta->worktree, sizeof r.worktree);
        memcpy(r.branch, meta->branch, sizeof r.branch);
        memcpy(r.base, meta->base, sizeof r.base);
        memcpy(r.seen, meta->seen, sizeof r.seen);
        memcpy(r.seen_branch, meta->seen_branch, sizeof r.seen_branch);
        memcpy(r.mode, meta->mode, sizeof r.mode);
        memcpy(r.review, meta->review, sizeof r.review);
        memcpy(r.proposals, meta->proposals, sizeof r.proposals);
        memcpy(r.parent, meta->parent, sizeof r.parent);
        r.plan = meta->plan;
        r.created = meta->created;
        r.updated = (i64)time(NULL);
        r.archived = archived;
        r.unseen = meta->unseen;
        r.shown = k == a->current;
        r.order = (i32)k;
        r.draft = draft;
        if (t) r.transcript = *t;
        if (q) r.queue = *q;
        if (s.chosen < 0 && s.thread) r.conversation = *ai_agent_conversation(s.thread);
        if (!thread_save(a->threads_dir, &r))
            app_set_status(app, "the thread could not be kept: %s", strerror(errno));
    }
    u64 signature = slot_signature(a, k, scratch.arena);
    if (signature != meta->saved && worth) meta->active = (i64)time(NULL);
    meta->saved = signature;
    meta->save_ns = os_now_ns();
    scratch_end(scratch);
}

// Threads are written as they change; one at work at most every two seconds.
static void threads_tick(App *app) {
    Agent *a = app->agent;
    if (!a->threads_dir || !a->keep_threads) return;
    u64 now = os_now_ns();
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 k = 0; k < a->slots.len; k++) {
        ThreadMeta *m = meta_at(a, k);
        if (slot_signature(a, k, scratch.arena) == m->saved) continue;
        Slot s = slot_at(a, k);
        if (slot_busy(&s) && m->saved && now - m->save_ns < THREAD_SAVE_NS) continue;
        save_slot(app, k, false);
    }
    scratch_end(scratch);
}

// A thread of Wye's own agent, with its own copy of the settings: another thread may use
// another model.
static AiAgent *new_ai_thread(App *app, AiConfig **config, const char *model, ToolEnv *env) {
    Agent *a = app->agent;
    *config = malloc(sizeof **config);
    ASSERT(*config);
    **config = a->config;
    (*config)->api_key = a->config.api_key ? strdup(a->config.api_key) : NULL;
    (*config)->image_api_key = a->config.image_api_key ? strdup(a->config.image_api_key) : NULL;
    if (model && model[0]) snprintf((*config)->model, sizeof(*config)->model, "%s", model);
    AiAgent *t = ai_agent_new(*config, env, wake, app);
    ai_agent_set_mcp(t, a->servers, a->server_count);
    ai_agent_set_mcp_apps(t, a->apps);
    return t;
}

static void input_open_with(App *app, Slot *s, Str text) {
    s->input_buf = buf_new(1, text);
    s->input = editor_new(s->input_buf);
    eview_init(app, &s->input_view, s->input);
    s->input_view.plain = s->input_view.wrap = true;
}

// A thread read from its file, ready to be shown: Wye's agent with the conversation from
// before, or an external agent that is handed what the thread had when it starts.
static Slot slot_from_record(App *app, ThreadRecord *r) {
    Agent *a = app->agent;
    Slot s = {.chosen = -1, .follow = true};
    ThreadMeta *m = &s.meta;
    memcpy(m->id, r->id, sizeof m->id);
    memcpy(m->root, r->root, sizeof m->root);
    memcpy(m->worktree, r->worktree, sizeof m->worktree);
    if (m->root[0] && !os_file_info(m->root).is_dir) {
        // Its worktree was removed since: it works in the project's folder now.
        char why[300];
        snprintf(why, sizeof why,
                 "The worktree of %s is gone: this thread now works in the project's folder.",
                 r->branch);
        transcript_add(&r->transcript, NOTE_INFO, str_from_cstr(why));
        m->root[0] = m->worktree[0] = 0;
    }
    memcpy(m->branch, r->branch, sizeof m->branch);
    memcpy(m->base, r->base, sizeof m->base);
    memcpy(m->seen, r->seen, sizeof m->seen);
    memcpy(m->seen_branch, r->seen_branch, sizeof m->seen_branch);
    seen_again(app, m);
    memcpy(m->mode, r->mode, sizeof m->mode);
    memcpy(m->review, r->review, sizeof m->review);
    memcpy(m->proposals, r->proposals, sizeof m->proposals);
    memcpy(m->session, r->session, sizeof m->session);
    memcpy(m->parent, r->parent, sizeof m->parent);
    m->plan = r->plan; // taken over
    r->plan = (AgentPlan){0};
    m->created = r->created ? r->created : (i64)time(NULL);
    m->active = r->updated ? r->updated : m->created;
    m->unseen = r->unseen;
    snprintf(s.name, sizeof s.name, "%s", r->name);
    snprintf(s.model, sizeof s.model, "%s", a->model);
    input_open_with(app, &s, r->draft);
    for (u32 i = 0; r->agent[0] && i < a->externals.len; i++)
        if (!strcmp(a->externals.items[i].name, r->agent)) s.chosen = (int)i;
    if (s.chosen >= 0) {
        m->history = r->transcript;
        m->held = r->queue;
        r->transcript = (Transcript){0};
        r->queue = (MessageQueue){0};
        return s;
    }
    snprintf(s.config_model, sizeof s.config_model, "%s", r->model[0] ? r->model : a->config.model);
    s.thread = new_ai_thread(app, &s.thread_config, s.config_model, meta_env(app, &s.meta));
    if (r->agent[0]) {
        char why[240];
        snprintf(why, sizeof why,
                 "%s is no longer in the settings: this thread goes on with Wye Agent, which "
                 "has not seen the conversation above.",
                 r->agent);
        transcript_add(&r->transcript, NOTE_INFO, str_from_cstr(why));
    }
    ai_agent_restore(s.thread, &r->conversation, &r->transcript, &r->queue);
    return s;
}

static void thread_scan(App *app, ThreadMeta *m);

static int by_order(const void *x, const void *y) {
    const ThreadSummary *a = x, *b = y;
    return a->order != b->order ? (a->order < b->order ? -1 : 1) : strcmp(a->id, b->id);
}

static void slot_mark_saved(App *app, u32 k) {
    ArenaMark scratch = scratch_begin(NULL);
    meta_at(app->agent, k)->saved = slot_signature(app->agent, k, scratch.arena);
    meta_at(app->agent, k)->save_ns = os_now_ns();
    scratch_end(scratch);
}

void agent_restore_threads(App *app) {
    Agent *a = app->agent;
    if (!a->threads_dir || !a->keep_threads || a->slots.len != 1) return;
    ArenaMark scratch = scratch_begin(NULL);
    ThreadSummary *list;
    u32 n = thread_list(a->threads_dir, scratch.arena, &list);
    qsort(list, n, sizeof *list, by_order);
    u32 restored = 0, shown = 0;
    for (u32 i = 0; i < n; i++) {
        if (list[i].archived || list[i].broken) continue;
        ThreadRecord r;
        Str why;
        if (!thread_load(a->threads_dir, list[i].id, &r, scratch.arena, &why)) continue;
        if (r.shown) shown = restored;
        Slot s = slot_from_record(app, &r);
        thread_record_free(&r);
        if (!restored) {
            // The empty thread there at the start gives its place.
            input_drop(a);
            end_thread(app);
            meta_free(&a->meta);
            a->slots.items[0] = s;
            slot_load(app, 0);
        } else {
            array_push(&a->slots, s);
        }
        restored++;
    }
    if (shown) slot_switch(app, shown);
    for (u32 k = 0; k < a->slots.len && restored; k++) slot_mark_saved(app, k);
    scratch_end(scratch);
    app->dirty = true;
}

// The list of threads: the open ones first, those that want the person at the top; then the
// closed ones, the last updated first.
static int state_rank(ThreadState s) {
    switch (s) {
    case THREAD_ASKING:
        return 0;
    case THREAD_FAILED:
        return 1;
    case THREAD_DONE:
        return 2;
    case THREAD_WORKING:
        return 3;
    default:
        return 4;
    }
}

static void ago(i64 when, char *out, usize cap) {
    i64 d = (i64)time(NULL) - when;
    if (when <= 0)
        snprintf(out, cap, "%s", "");
    else if (d < 60)
        snprintf(out, cap, "just now");
    else if (d < 3600)
        snprintf(out, cap, "%lld min ago", (long long)(d / 60));
    else if (d < 86400)
        snprintf(out, cap, "%lld h ago", (long long)(d / 3600));
    else
        snprintf(out, cap, "%lld days ago", (long long)(d / 86400));
}

static void thread_opened(App *app, const PickItem *item, Str text);

// What the list of threads says of an open one, under its title: what it is doing, what it may
// do, where it works, what it proposed that is still to review, and when it last did something.
static void thread_overview(App *app, u32 k, char *out, usize cap) {
    Agent *a = app->agent;
    Slot s = slot_at(a, k);
    const ThreadMeta *m = &s.meta;
    u32 changes = 0;
    for (usize i = 0; i < a->changes.len; i++)
        changes += !strcmp(a->changes.items[i].thread, m->id);
    char when[32], count[40], branch[160];
    const char *folder;
    if (thread_where(app, m, branch, sizeof branch, &folder) == WHERE_PROJECT)
        snprintf(branch, sizeof branch, "project folder");
    ago(m->active, when, sizeof when);
    if (changes)
        snprintf(count, sizeof count, "%u change%s to review", changes, changes == 1 ? "" : "s");
    else
        snprintf(count, sizeof count, "nothing to review");
    snprintf(out, cap, "%s \xc2\xb7 %s \xc2\xb7 %s \xc2\xb7 %s%s%s \xc2\xb7 %s",
             thread_state_name(slot_state(&s)), mode_label(app, m), branch, count,
             when[0] ? ", active " : "", when,
             slot_agent_name(a, &s)[0] ? slot_agent_name(a, &s) : "Wye Agent");
}

static void threads_list_open(App *app) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    array_clear(&a->listed);
    for (int rank = 0; rank <= 4; rank++) {
        for (u32 k = 0; k < a->slots.len; k++) {
            Slot s = slot_at(a, k);
            ThreadState st = slot_state(&s);
            if (state_rank(st) != rank) continue;
            PickItem item = {.ref = (u32)a->listed.len};
            char title[96];
            slot_title(&s, title, sizeof title);
            snprintf(item.label, sizeof item.label, "%s%s", title,
                     k == a->current ? "  \xe2\x9c\x93" : "");
            snprintf(item.detail, sizeof item.detail, "%s", thread_state_name(st));
            thread_overview(app, k, item.sub, sizeof item.sub);
            array_push(&app->win->picker.all, item);
            Listed l = {.open = (i32)k};
            memcpy(l.id, s.meta.id, sizeof l.id);
            array_push(&a->listed, l);
        }
    }
    ArenaMark scratch = scratch_begin(NULL);
    ThreadSummary *list;
    u32 n = a->threads_dir ? thread_list(a->threads_dir, scratch.arena, &list) : 0;
    for (u32 i = 0; i < n; i++) {
        bool open = false;
        for (u32 k = 0; k < a->slots.len && !open; k++)
            open = !strcmp(meta_at(a, k)->id, list[i].id);
        if (open || list[i].broken) continue;
        PickItem item = {.ref = (u32)a->listed.len};
        char when[32];
        ago(list[i].updated, when, sizeof when);
        snprintf(item.label, sizeof item.label, "%s", list[i].title);
        snprintf(item.detail, sizeof item.detail, "closed");
        snprintf(item.sub, sizeof item.sub, "closed \xc2\xb7 %s \xc2\xb7 active %s%s%s",
                 list[i].branch[0] ? list[i].branch : "project folder", when,
                 list[i].agent[0] ? " \xc2\xb7 " : "", list[i].agent);
        array_push(&app->win->picker.all, item);
        Listed l = {.open = -1};
        memcpy(l.id, list[i].id, sizeof l.id);
        array_push(&a->listed, l);
    }
    scratch_end(scratch);
    picker_open_list(app, "Open a thread...", thread_opened);
    app->win->picker.two_lines = true;
}

// Opens a thread by its id: shows it when it is open, reads it from its file otherwise.
static bool thread_open_id(App *app, const char *id) {
    Agent *a = app->agent;
    for (u32 k = 0; k < a->slots.len; k++)
        if (!strcmp(meta_at(a, k)->id, id)) {
            slot_switch(app, k);
            return true;
        }
    if (!a->threads_dir) return false;
    ArenaMark scratch = scratch_begin(NULL);
    ThreadRecord r;
    Str why;
    bool ok = thread_load(a->threads_dir, id, &r, scratch.arena, &why);
    if (ok) {
        Slot s = slot_from_record(app, &r);
        thread_record_free(&r);
        array_push(&a->slots, s);
        u32 k = (u32)a->slots.len - 1;
        slot_switch(app, k);
        save_slot(app, a->current, false); // open again: no longer closed
    } else {
        app_set_status(app, "the thread cannot be read: %.*s", STR_ARG(why));
    }
    scratch_end(scratch);
    return ok;
}

static void thread_opened(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref >= app->agent->listed.len) return;
    char id[40];
    memcpy(id, app->agent->listed.items[item->ref].id, sizeof id);
    if (thread_open_id(app, id)) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
}

// The next thread that wants the person, after the one shown: one that asks before one that
// finished.
static bool next_attention(App *app) {
    Agent *a = app->agent;
    u32 n = (u32)a->slots.len;
    for (int rank = 0; rank <= 2; rank++)
        for (u32 i = 1; i <= n; i++) {
            u32 k = (a->current + i) % n;
            Slot s = slot_at(a, k);
            if (state_rank(slot_state(&s)) != rank) continue;
            slot_switch(app, k);
            app_show_side(app, SIDE_AGENT);
            app->win->focus = FOCUS_AGENT;
            return true;
        }
    return false;
}

static void delete_answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    if (item->ref != 0) return;
    // Another thread came to the front while the question was open: that one was not asked about.
    if (strcmp(a->meta.id, app->win->asked.thread) != 0) {
        app_set_status(app, "the thread in front changed: nothing was deleted");
        return;
    }
    if (a->threads_dir) thread_delete(a->threads_dir, a->meta.id);
    // Its browser goes with it: the profile it signed in with, what it saved and recorded.
    char browser_dir[1200];
    if (thread_browser_dir(&a->meta, browser_dir, sizeof browser_dir)) {
        agent_browser_thread_gone(app, a->meta.id);
        if (a->meta.web) web_thread_browser_close(a->meta.web->thread);
        browser_data_remove(browser_dir);
    }
    a->meta.saved = 0;
    a->meta.id[0] = 0; // nothing is written for it any more
    slot_close(app, a->current);
    app_set_status(app, "the thread was deleted");
}

// --- permission modes ----------------------------------------------------------------------------

// A setting of the agent changed by the person is marked in the conversation, where it
// happened; see transcript_change.
static void mark_change(App *app, const char *what, const char *before, const char *now,
                        const char *text) {
    Transcript *t = transcript(app->agent);
    if (t)
        transcript_change(t, what, str_from_cstr(before), str_from_cstr(now), str_from_cstr(text));
}

// Following the agent on or off, marked in the conversation like its other settings, with
// Undo beside the mark while nothing was said after it.
static void follow_set(App *app, bool on) {
    Agent *a = app->agent;
    if (a->following == on) return;
    a->following = on;
    mark_change(app, "follow", on ? "off" : "on", on ? "on" : "off",
                on ? "Follow on" : "Follow off");
    app_set_status(app, on ? "following the agent until you do something in the editors"
                           : "no longer following the agent");
    app->dirty = true;
}

static void mode_set(App *app, ToolMode mode) {
    Agent *a = app->agent;
    ToolMode before = thread_mode(app, &a->meta);
    snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(mode));
    env_apply(app, &a->meta);
    char text[64];
    snprintf(text, sizeof text, "Permission mode: %s", tool_mode_name(mode));
    mark_change(app, "mode", tool_mode_name(before), tool_mode_name(mode), text);
    app_set_status(app, "%s",
                   mode == TOOL_MODE_PLAN
                       ? "plan mode: the agent reads and answers with a plan; it changes nothing"
                   : !a->trusted ? "the agent runs no commands: the folder is not trusted"
                   : mode == TOOL_MODE_AUTO
                       ? (a->sandbox
                              ? "commands run without asking, confined to the thread's folder"
                              : "no sandbox here: each command is still asked")
                       : "each command is asked before it runs");
    app->dirty = true;
}

static void mode_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref < TOOL_MODE_COUNT) mode_set(app, (ToolMode)item->ref);
}

static void mode_choose(App *app) {
    Agent *a = app->agent;
    static const char *const labels[TOOL_MODE_COUNT] = {
        "Ask before each command", "Run commands without asking (confined)",
        "Plan: read, change nothing, answer with a plan"};
    ToolMode now = thread_mode(app, &a->meta);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < TOOL_MODE_COUNT; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s%s", labels[i],
                 i == (u32)now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s",
                 i == TOOL_MODE_PLAN                  ? ""
                 : !a->trusted                        ? "the folder is not trusted: no commands"
                 : i == TOOL_MODE_AUTO && !a->sandbox ? "no sandbox here: still asked"
                                                      : "");
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Permission mode of this thread...", mode_chosen);
    app->win->picker.preselect = (u32)now;
}

static void trust_answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    if (item->ref != 1) return;
    config_trust(str_from_cstr(app->root));
    a->trusted = true;
    app_trust_changed(app);
    app_set_status(app, "trusted: agents may run commands here, and the project's language "
                        "servers and setup files are used");
}

static void trust_ask(App *app) {
    Agent *a = app->agent;
    if (app->no_project || a->trusted) {
        app_set_status(app, a->trusted ? "this folder is trusted already" : "no project is open");
        return;
    }
    // "Not now" first: an Enter meant for something else must not say yes.
    static const char *const choices[] = {"Not now", "Trust this folder"};
    app_ask(app,
            "Let agents run commands in this folder? Trusting it also lets its language "
            "servers, tasks and setup files run.",
            choices, 2, trust_answered);
}

// --- a worktree per thread ---------------------------------------------------------------------

// The slot of a thread by its id, or -1.
static i32 slot_of_id(Agent *a, const char *id) {
    for (u32 k = 0; k < a->slots.len; k++)
        if (id[0] && !strcmp(meta_at(a, k)->id, id)) return (i32)k;
    return -1;
}

typedef struct ThreadScan {
    App *app;
    char id[40];
    char *root;
    ProjectSnapshot *snap;
} ThreadScan;

static void thread_scan_done(void *arg) {
    ThreadScan *j = arg;
    i32 k = slot_of_id(j->app->agent, j->id);
    if (k >= 0) {
        ThreadMeta *m = meta_at(j->app->agent, (u32)k);
        m->scanning = false;
        project_snapshot_free(m->next_project);
        m->next_project = j->snap; // taken when the thread is idle: its tools may be reading
        j->snap = NULL;
    }
    project_snapshot_free(j->snap);
    free(j->root);
    free(j);
}

static void thread_scan_work(void *arg) {
    ThreadScan *j = arg;
    j->snap = project_scan(j->root);
    pool_post_main(j->app->pool, thread_scan_done, j);
}

// The files of a thread's worktree, scanned again: when it starts and before each message.
static void thread_scan(App *app, ThreadMeta *m) {
    if (!m->root[0] || m->scanning || m->making) return;
    ThreadScan *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    memcpy(j->id, m->id, sizeof j->id);
    j->root = strdup(m->root);
    m->scanning = true;
    pool_submit_named(app->pool, "Agent", thread_scan_work, j);
}

typedef struct WorktreeJob {
    App *app;
    char id[40];
    char *root;     // the project's folder
    char *data_dir; // where worktrees are made
    char *slug;
    bool trusted; // the project's setup files may be followed
    // Results.
    bool ok;
    char *error;
    char *path;   // the worktree's top
    char *folder; // the project's folder inside it
    char branch[160], base[160];
    u32 links;
    bool prepare; // .agents/prepare is there to run
    ProjectSnapshot *snap;
} WorktreeJob;

static void worktree_made(void *arg);

static void worktree_work(void *arg) {
    WorktreeJob *j = arg;
    Arena *arena = arena_new(0);
    Str top, base, why = S("");
    if (!worktree_repo_of(arena, j->root, &top, &base, &why)) {
        j->error =
            strdup(str_cstr(arena, str_fmt(arena, "not in a git repository: %.*s", STR_ARG(why))));
    } else {
        // The worktree mirrors the repository's top; the thread works in the same folder of it
        // as the project is of the repository.
        Str rel = str_sub(str_from_cstr(j->root), MIN(top.len, strlen(j->root)), strlen(j->root));
        char *path = str_cstr(arena, str_fmt(arena, "%s/worktrees/%016llx/%s-%.6s", j->data_dir,
                                             (unsigned long long)str_hash(top), j->slug,
                                             j->id + strlen(j->id) - 6));
        snprintf(j->branch, sizeof j->branch, "wye/%s-%.4s", j->slug, j->id + strlen(j->id) - 4);
        snprintf(j->base, sizeof j->base, "%.*s", STR_ARG(base));
        char *top_c = str_cstr(arena, top);
        if (worktree_add(arena, top_c, path, j->branch, j->base, &why)) {
            j->ok = true;
            j->path = strdup(path);
            j->folder = strdup(str_cstr(arena, str_fmt(arena, "%s%.*s", path, STR_ARG(rel))));
            if (j->trusted) {
                Str text;
                char *linked = str_cstr(arena, str_fmt(arena, "%.*s/.agents/linked", STR_ARG(top)));
                Str links[WORKTREE_LINKS_MAX];
                if (os_read_file(arena, linked, &text))
                    j->links =
                        worktree_link(arena, top_c, path, links,
                                      worktree_parse_links(arena, text, links, WORKTREE_LINKS_MAX));
                j->prepare =
                    os_file_info(str_cstr(arena, str_fmt(arena, "%s/.agents/prepare", path)))
                        .exists;
            }
            j->snap = project_scan(j->folder);
        } else {
            j->error = strdup(str_cstr(arena, why));
        }
    }
    arena_free(arena);
    pool_post_main(j->app->pool, worktree_made, j);
}

static void worktree_job_free(WorktreeJob *j) {
    free(j->root);
    free(j->data_dir);
    free(j->slug);
    free(j->error);
    free(j->path);
    free(j->folder);
    project_snapshot_free(j->snap);
    free(j);
}

static void start_external(App *app);

static void worktree_made(void *arg) {
    WorktreeJob *j = arg;
    App *app = j->app;
    Agent *a = app->agent;
    i32 k = a ? slot_of_id(a, j->id) : -1;
    if (k < 0) {
        // Closed while it was being made: the worktree goes too, being empty.
        if (j->ok) {
            Arena *arena = arena_new(0);
            Str top, base, why;
            if (worktree_repo_of(arena, j->root, &top, &base, &why))
                worktree_remove(arena, str_cstr(arena, top), j->path, &why);
            arena_free(arena);
        }
        worktree_job_free(j);
        return;
    }
    ThreadMeta *m = meta_at(a, (u32)k);
    m->making = false;
    if (!j->ok) {
        app_set_status(app, "no worktree for the thread: %s", j->error ? j->error : "?");
        m->branch[0] = 0;
        free(m->start_prompt);
        m->start_prompt = NULL;
        worktree_job_free(j);
        app->dirty = true;
        return;
    }
    // Before the folder is written: an environment made while there was none borrows the
    // project's own, which is not this thread's to free.
    bool owned_root = m->root[0] != 0;
    snprintf(m->root, sizeof m->root, "%s", j->folder);
    snprintf(m->worktree, sizeof m->worktree, "%s", j->path);
    memcpy(m->branch, j->branch, sizeof m->branch);
    memcpy(m->base, j->base, sizeof m->base);
    project_snapshot_free(m->project);
    m->project = j->snap;
    j->snap = NULL;
    if (m->env) {
        if (owned_root) free((char *)m->env->root);
        m->env->root = strdup(m->root);
        m->env->project = m->project;
    }
    char said[400];
    snprintf(said, sizeof said, "the thread works in its own worktree on %s, from %s%s", m->branch,
             m->base, j->links ? "; ignored files of the project are linked into it" : "");
    app_set_status(app, "%s", said);
    if (j->prepare) terminal_run(app, "prepare worktree", S("./.agents/prepare"), j->path, NULL);
    if ((u32)k == a->current && a->chosen >= 0) start_external(app);
    if (m->start_prompt) {
        char *prompt = m->start_prompt, id[40];
        m->start_prompt = NULL;
        memcpy(id, m->id, sizeof id);
        ArenaMark scratch = scratch_begin(NULL);
        Str why;
        if (!agent_thread_send(app, str_from_cstr(id), str_from_cstr(prompt), scratch.arena, &why))
            app_set_status(app, "the thread's first message was not sent: %.*s", STR_ARG(why));
        scratch_end(scratch);
        free(prompt);
    }
    worktree_job_free(j);
    app->dirty = true;
}

// A new thread, not shown, named `text`, that waits for a worktree of its own: it is made on
// the thread pool. Grows the array of slots.
static u32 worktree_slot(App *app, Str text, const Slot *like) {
    Agent *a = app->agent;
    u32 k = slot_add(a, like);
    Slot *s = &a->slots.items[k];
    snprintf(s->name, sizeof s->name, "%.*s", (int)MIN(text.len, sizeof s->name - 1), text.ptr);
    while (s->name[0] && !utf8_valid(str_from_cstr(s->name))) s->name[strlen(s->name) - 1] = 0;
    s->meta.making = true;
    snprintf(s->meta.branch, sizeof s->meta.branch, "(being made)");
    WorktreeJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    memcpy(j->id, s->meta.id, sizeof j->id);
    j->root = strdup(app->root);
    ArenaMark scratch = scratch_begin(NULL);
    j->data_dir = strdup(str_cstr(scratch.arena, config_data_dir(scratch.arena)));
    j->slug = strdup(str_cstr(scratch.arena, worktree_slug(scratch.arena, text)));
    scratch_end(scratch);
    j->trusted = config_is_trusted(str_from_cstr(app->root));
    pool_submit_named(app->pool, "Agent", worktree_work, j);
    return k;
}

static void worktree_named(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Agent *a = app->agent;
    text = str_trim(text);
    // A new thread, as agent-new-thread makes, that waits for its folder.
    Slot keep = live(a);
    a->slots.items[a->current] = keep;
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, worktree_slot(app, text, &keep));
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app_set_status(app, "making a worktree for the thread...");
}

// Unsaved text in the worktree, which removing it would lose.
static bool unsaved_under(App *app, const char *dir) {
    usize n = strlen(dir);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        const char *p = od->path;
        if (p && !strncmp(p, dir, n) && (p[n] == '/' || !p[n]) && doc_is_dirty(od->doc))
            return true;
    }
    return false;
}

typedef struct RemoveJob {
    App *app;
    char *root, *path, *base, *branch;
    char said[400];
} RemoveJob;

static void worktree_removed(void *arg) {
    RemoveJob *j = arg;
    if (j->app->agent) app_set_status(j->app, "%s", j->said);
    free(j->root);
    free(j->path);
    free(j->base);
    free(j->branch);
    free(j);
}

static void remove_work(void *arg) {
    RemoveJob *j = arg;
    Arena *arena = arena_new(0);
    Str top, head, why = S("");
    const char *unsafe = worktree_unsafe(arena, j->path, j->base);
    if (unsafe)
        snprintf(j->said, sizeof j->said, "the worktree of %s is kept: %s", j->branch, unsafe);
    else if (!worktree_repo_of(arena, j->root, &top, &head, &why) ||
             !worktree_remove(arena, str_cstr(arena, top), j->path, &why))
        snprintf(j->said, sizeof j->said, "the worktree of %s is kept: %.*s", j->branch,
                 STR_ARG(why));
    else
        snprintf(j->said, sizeof j->said, "the worktree was removed; the branch %s stays",
                 j->branch);
    arena_free(arena);
    pool_post_main(j->app->pool, worktree_removed, j);
}

// A thread closed with a worktree: the worktree goes when nothing in it would be lost.
static void worktree_cleanup(App *app, const ThreadMeta *m) {
    if (!m->worktree[0] || m->making) return;
    const char *path = m->worktree;
    if (unsaved_under(app, path)) {
        app_set_status(app, "the worktree of %s is kept: it has unsaved changes", m->branch);
        return;
    }
    RemoveJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->root = strdup(app->root);
    j->path = strdup(path);
    j->base = strdup(m->base);
    j->branch = strdup(m->branch);
    pool_submit_named(app->pool, "Agent", remove_work, j);
}

static void open_worktree_window(App *app) {
    Agent *a = app->agent;
    // Its own worktree, or the one its agent made and works in.
    const char *folder = a->meta.seen[0] ? a->meta.seen : a->meta.root;
    if (!folder[0]) {
        app_set_status(app, "this thread works in the project's folder, not a worktree");
        return;
    }
    // A window of this process on the worktree: the one it has when it is open already.
    char root[sizeof a->meta.seen];
    snprintf(root, sizeof root, "%s", folder);
    if (!wye_open_path(app->wye, root, false, 0))
        app_set_status(app, "cannot open %s in a new window", root);
}

// --- a thread's work, taken to the project -------------------------------------------------------

// What the person does with a worktree thread's branch. Each first commits what the agent left
// in the worktree, with the thread's title as the message.
typedef enum WorkKind {
    WORK_REVIEW, // review the branch since its base, in this window
    WORK_MERGE,  // merge it into the branch the project has checked out
    WORK_SQUASH, // the same, staged and not committed
    WORK_PULL,   // push it to origin and open a pull request
} WorkKind;

typedef struct WorkJob {
    App *app;
    WorkKind kind;
    char *root, *path, *branch, *base, *title;
    bool ok, made, conflicts;
    char into[200]; // the project's branch, for a merge
    char top[1024]; // the repository's top
    char url[600];  // the pull request's page
    char said[600];
} WorkJob;

static void work_free(WorkJob *j) {
    free(j->root);
    free(j->path);
    free(j->branch);
    free(j->base);
    free(j->title);
    free(j);
}

static void work_done(void *arg);

static void work_run(void *arg) {
    WorkJob *j = arg;
    Arena *arena = arena_new(0);
    Str why = S(""), top, into;
    j->ok = worktree_commit_all(arena, j->path, str_from_cstr(j->title), &j->made, &why);
    if (j->ok && j->kind != WORK_REVIEW) {
        j->ok = worktree_repo_of(arena, j->root, &top, &into, &why);
        if (j->ok) {
            snprintf(j->top, sizeof j->top, "%.*s", STR_ARG(top));
            snprintf(j->into, sizeof j->into, "%.*s", STR_ARG(into));
        }
    }
    if (j->ok && (j->kind == WORK_MERGE || j->kind == WORK_SQUASH))
        j->ok = worktree_merge(arena, j->top, str_from_cstr(j->branch), j->kind == WORK_SQUASH,
                               &j->conflicts, &why);
    if (j->ok && j->kind == WORK_PULL) {
        Str url;
        HostRemote remote;
        if (!worktree_origin(arena, j->top, &url)) {
            j->ok = false;
            why = S("the repository has no remote named origin");
        } else if (!hosting_remote_parse(arena, url, &remote)) {
            j->ok = false;
            why = str_fmt(arena,
                          "origin (%.*s) is not a repository Wye can open a pull request "
                          "on",
                          (int)MIN(url.len, 200), url.ptr);
        } else {
            Str page = hosting_compare_url(arena, &remote, str_from_cstr(j->base),
                                           str_from_cstr(j->branch));
            snprintf(j->url, sizeof j->url, "%.*s", STR_ARG(page));
        }
    }
    if (!j->ok) snprintf(j->said, sizeof j->said, "%.*s", STR_ARG(why));
    arena_free(arena);
    pool_post_main(j->app->pool, work_done, j);
}

static void work_done(void *arg) {
    WorkJob *j = arg;
    App *app = j->app;
    if (!app->agent) {
        work_free(j);
        return;
    }
    const char *committed = j->made ? " (what was left in its worktree was committed first)" : "";
    ArenaMark scratch = scratch_begin(NULL);
    if (!j->ok) {
        app_set_status(app, "%s: %s", j->branch, j->said);
    } else if (j->kind == WORK_REVIEW) {
        review_open(app,
                    str_cstr(scratch.arena, str_fmt(scratch.arena, "%s...%s", j->base, j->branch)),
                    S(""));
        app_set_status(app, "reviewing %s since %s%s", j->branch, j->base, committed);
    } else if (j->kind == WORK_MERGE) {
        app_set_status(app, "%s merged into %s%s", j->branch, j->into, committed);
    } else if (j->kind == WORK_SQUASH) {
        app_set_status(app, "the changes of %s are staged on %s: commit them from the git panel%s",
                       j->branch, j->into, committed);
    } else {
        // Pushed in a terminal, where git can ask for what it needs; then the page that opens
        // the pull request.
        Str cmd = str_fmt(scratch.arena, "git -c core.hooksPath=/dev/null push -u origin %.*s",
                          STR_ARG(command_quote(scratch.arena, str_from_cstr(j->branch))));
        if (!app->opt.hidden) terminal_run(app, "push", cmd, j->top, NULL);
        window_open_url(app->win->window, j->url);
        app_set_status(app, "pushing %s; the pull request opens at %s%s", j->branch, j->url,
                       committed);
    }
    scratch_end(scratch);
    work_free(j);
    app->dirty = true;
}

static void work_start(App *app, WorkKind kind) {
    Agent *a = app->agent;
    if (!a->meta.worktree[0] || a->meta.making) {
        app_set_status(app, a->meta.making ? "the thread's worktree is still being made"
                                           : "this thread works in the project's folder, not "
                                             "in a worktree of its own");
        return;
    }
    if (unsaved_under(app, a->meta.worktree)) {
        app_set_status(app, "accept or reject the thread's proposed changes first, and save its "
                            "files");
        return;
    }
    WorkJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    char title[96];
    Slot s = live(a);
    slot_title(&s, title, sizeof title);
    j->app = app;
    j->kind = kind;
    j->root = strdup(app->root);
    j->path = strdup(a->meta.worktree);
    j->branch = strdup(a->meta.branch);
    j->base = strdup(a->meta.base);
    j->title = strdup(title);
    pool_submit_named(app->pool, "Agent", work_run, j);
    app_set_status(app, "%s...", kind == WORK_REVIEW ? "preparing the review" : "working");
}

static void work_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    work_start(app, (WorkKind)item->ref);
}

// Merge, squash or a pull request: chosen in a list that names the branch.
static void work_choose(App *app) {
    Agent *a = app->agent;
    if (!a->meta.worktree[0]) {
        work_start(app, WORK_MERGE); // says why not
        return;
    }
    array_clear(&app->win->picker.all);
    static const struct {
        WorkKind kind;
        const char *label, *sub;
    } k_choices[] = {
        {WORK_MERGE, "Merge into the Project's Branch",
         "a merge commit on the branch the project has checked out"},
        {WORK_SQUASH, "Squash into the Project's Branch",
         "its changes staged there, to commit from the git panel"},
        {WORK_PULL, "Push and Open a Pull Request",
         "pushed to origin in a terminal, then the page that opens the pull request"},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_choices); i++) {
        PickItem item = {.ref = k_choices[i].kind};
        snprintf(item.label, sizeof item.label, "%s", k_choices[i].label);
        snprintf(item.sub, sizeof item.sub, "%s", k_choices[i].sub);
        array_push(&app->win->picker.all, item);
    }
    char title[200];
    snprintf(title, sizeof title, "Take the work of %s...", a->meta.branch);
    picker_open_list(app, title, work_chosen);
    app->win->picker.two_lines = true;
}

// The working marks turn one step at a time; the loop is woken for each.
#define SPIN_STEPS 8
#define SPIN_STEP_NS 125000000ull

static u64 spin_step(const App *app) {
    return app->now_ns / SPIN_STEP_NS;
}

// A ring of dots with a bright one going round: the thread is at work.
static void draw_spinner(App *app, f32 cx, f32 cy, f32 radius, Color c) {
    f32 dot = MAX(2, roundf(radius * 0.5f));
    u32 head = (u32)(spin_step(app) % SPIN_STEPS);
    for (u32 i = 0; i < SPIN_STEPS; i++) {
        f32 angle = (f32)i * 6.2831853f / SPIN_STEPS - 1.5707963f;
        u32 behind = (head + SPIN_STEPS - i) % SPIN_STEPS;
        RectF d = {roundf(cx + cosf(angle) * radius - dot * 0.5f),
                   roundf(cy + sinf(angle) * radius - dot * 0.5f), dot, dot};
        Color shade = color_alpha(c, 1.0f - 0.11f * (f32)behind);
        gfx_rect_styled(app->win->renderer, d, shade, dot * 0.5f, 0, shade);
    }
}

// A round mark with a ? in it: the thread waits for the person's answer. It
// stays still, so that it reads apart from the one that turns.
static void draw_asking(App *app, f32 cx, f32 cy, f32 size, Color under) {
    RectF b = {roundf(cx - size * 0.5f), roundf(cy - size * 0.5f), size, size};
    gfx_rect_styled(app->win->renderer, b, g_theme.warn, size * 0.5f, 0, g_theme.warn);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 w = text_width(app->win->ui_fonts, S("?"));
    draw_text(app->win->renderer, app->win->ui_fonts, S("?"), roundf(cx - w * 0.5f),
              roundf(cy - um.line_height * 0.5f) + um.baseline, under, b.x, b.x + b.w);
}

// A tab's text: the thread's title. Its mark, when it works or asks, is drawn
// before it.
// A thread given its task by another one's delegate call begins with an arrow.
static void tab_label(const Agent *a, u32 k, char *out, usize cap) {
    Slot s = slot_at(a, k);
    char title[96];
    slot_title(&s, title, sizeof title);
    snprintf(out, cap, "%s%s", s.meta.parent[0] ? "\xe2\x86\xb3 " : "", title);
}

static f32 tab_mark_width(App *app, const Agent *a, u32 k) {
    Slot s = slot_at(a, k);
    return slot_state(&s) != THREAD_IDLE ? px(app, 18) : 0;
}

// A still dot: the thread finished (accent) or failed (bad) since the person last looked.
static void draw_unseen(App *app, f32 cx, f32 cy, f32 size, Color c) {
    RectF b = {roundf(cx - size * 0.5f), roundf(cy - size * 0.5f), size, size};
    gfx_rect_styled(app->win->renderer, b, c, size * 0.5f, 0, c);
}

static f32 tab_width(App *app, u32 k, f32 fair, f32 pad, f32 close_w) {
    char label[120];
    tab_label(app->agent, k, label, sizeof label);
    return MIN(pad + tab_mark_width(app, app->agent, k) +
                   ceilf(text_width(app->win->ui_fonts, str_from_cstr(label))) + px(app, 8) +
                   close_w + px(app, 4),
               fair);
}

AgentActivity agent_activity(App *app) {
    Agent *a = app->agent;
    AgentActivity most = AGENT_IDLE;
    for (u32 k = 0; a && k < a->slots.len; k++) {
        Slot s = slot_at(a, k);
        most = MAX(most, slot_activity(&s));
    }
    return most;
}

f32 agent_pulse(App *app) {
    u64 period = 2 * SPIN_STEPS;
    f32 t = (f32)(spin_step(app) % period) / (f32)period;
    return 0.5f - 0.5f * cosf(t * 6.2831853f);
}

u32 agent_wait_ms(App *app, u32 ms) {
    // A frame at a time while lines an agent wrote are losing their tint.
    if (app->now_ns < app->agent->tint_until_ns) ms = MIN(ms, 16);
    // A Copy button goes back from Copied.
    u64 copied_end = app->agent->code_copied_ns + COPIED_NS;
    if (app->agent->code_copied && app->now_ns < copied_end)
        ms = MIN(ms, (u32)((copied_end - app->now_ns) / 1000000) + 1);
    if (agent_activity(app) != AGENT_WORKING) return ms;
    u64 now = os_now_ns(), next = (now / SPIN_STEP_NS + 1) * SPIN_STEP_NS;
    return (u32)MIN((u64)ms, (next - now) / 1000000 + 1);
}

// The field of the thread shown goes aside into `s`; another one is loaded next.
static void input_stash(Agent *a, Slot *s) {
    s->input_buf = a->input_buf;
    s->input = a->input;
    s->input_view = a->input_view;
    s->attached = a->attached;
    s->attached_bytes = a->attached_bytes;
    a->input_buf = NULL;
    a->input = NULL;
    a->attached = (Attachments){0};
    a->attached_bytes = 0;
}

// The field of the thread shown, dropped with it.
static void input_drop(Agent *a) {
    Slot s = {0};
    input_stash(a, &s);
    slot_free_input(&s);
}

// Loads slots[k] into the fields of the thread shown; the field there must
// have been stashed or dropped first.
static void slot_load(App *app, u32 k) {
    Agent *a = app->agent;
    Slot s = a->slots.items[k];
    a->slots.items[k] = (Slot){0};
    a->current = k;
    a->chosen = s.chosen;
    a->thread = s.thread;
    a->thread_config = s.thread_config;
    a->acp = s.acp;
    a->scroll = s.scroll;
    a->follow = s.follow;
    snprintf(a->model, sizeof a->model, "%s", s.model);
    snprintf(a->config.model, sizeof a->config.model, "%s", s.config_model);
    snprintf(a->thread_name, sizeof a->thread_name, "%s", s.name);
    a->meta = s.meta;
    // Each thread has its own field: what was typed in one stays with it.
    if (s.input) {
        a->input_buf = s.input_buf;
        a->input = s.input;
        a->input_view = s.input_view;
    } else {
        input_open(app, a);
    }
    a->attached = s.attached;
    a->attached_bytes = s.attached_bytes;
    a->editing = s.editing;
    a->asked = 0;
    a->asked_ai = 0;
    a->asking = false;
    a->rows_of = NULL;
    a->seen = NULL;
    array_clear(&a->rows);
    a->selected = a->selecting = false;
    app->dirty = true;
}

static void slot_switch(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slots.len || k == a->current) return;
    if (a->asking && app->win->picker.open) picker_close(app);
    a->slots.items[a->current] = live(a);
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, k);
}

static void start_external(App *app);
static void clear_input(Agent *a);

// A new thread, not shown, that talks to what `like` talks to. Grows the array of slots.
static u32 slot_add(Agent *a, const Slot *like) {
    u32 k = (u32)a->slots.len;
    array_push(&a->slots, ((Slot){.chosen = like->chosen, .follow = true}));
    Slot *s = &a->slots.items[k];
    meta_new(&s->meta);
    snprintf(s->model, sizeof s->model, "%s", like->model);
    snprintf(s->config_model, sizeof s->config_model, "%s", like->config_model);
    return k;
}

// A new thread with what the one shown talks to; the others go on.
static void slot_new(App *app) {
    Agent *a = app->agent;
    Slot s = live(a);
    a->slots.items[a->current] = s;
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, slot_add(a, &s));
    if (a->chosen >= 0) start_external(app);
}

static void slot_close(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slots.len) return;
    // Closed, not gone: the list of threads opens it again. Its worktree goes when nothing
    // in it would be lost.
    save_slot(app, k, true);
    worktree_cleanup(app, meta_at(a, k));
    if (k == a->current) {
        end_thread(app);
        meta_free(&a->meta);
    } else {
        slot_free(&a->slots.items[k]);
    }
    if (a->slots.len == 1) { // the last one stays, empty
        a->thread_name[0] = 0;
        clear_input(a);
        meta_new(&a->meta);
        a->scroll = 0;
        app->dirty = true;
        return;
    }
    Slot keep = live(a);
    bool was_current = k == a->current;
    array_remove(&a->slots, k);
    if (was_current) {
        input_drop(a);
        slot_load(app, MIN(k, a->slots.len - 1));
    } else {
        if (k < a->current) a->current--;
        a->slots.items[a->current] = (Slot){0};
        (void)keep;
    }
    app->dirty = true;
}

// Moves the thread at `from` to the place `to`, past the ones between; the thread shown
// stays shown.
static void slot_move(App *app, u32 from, u32 to) {
    Agent *a = app->agent;
    if (from >= a->slots.len || to >= a->slots.len || from == to) return;
    // What notify_tick knows of a thread goes with it, or one that asks would say so again.
    bool watched = a->watched.len >= a->slots.len;
    for (u32 k = from; k != to;) {
        u32 next = from < to ? k + 1 : k - 1;
        Slot slot = a->slots.items[k];
        a->slots.items[k] = a->slots.items[next];
        a->slots.items[next] = slot;
        if (watched) {
            AiWatch watch = a->watch.items[k];
            a->watch.items[k] = a->watch.items[next];
            a->watch.items[next] = watch;
            const void *who = a->watched.items[k];
            a->watched.items[k] = a->watched.items[next];
            a->watched.items[next] = who;
        }
        if (a->current == k)
            a->current = next;
        else if (a->current == next)
            a->current = k;
        k = next;
    }
    // A thread's file says where its tab is, for the next start.
    for (u32 k = MIN(from, to); k <= MAX(from, to); k++) save_slot(app, k, false);
    app->dirty = true;
}

// The thread in front of whose tab the one dragged would go, let go at x, y: slots.len for
// after the last. False outside the strip.
static bool tab_drop_before(const Agent *a, f32 x, f32 y, u32 *before) {
    if (!a->tab_moving || !rect_contains(a->strip, x, y)) return false;
    u32 i = 0;
    while (i < a->slot_tabs.len && a->slot_tabs.items[i].x + a->slot_tabs.items[i].w * 0.5f < x)
        i++;
    *before = a->first_tab + i;
    return true;
}

static void renamed(App *app, const PickItem *item, Str text) {
    Agent *a = app->agent;
    text = str_trim(text);
    snprintf(a->thread_name, sizeof a->thread_name, "%.*s",
             (int)MIN(text.len, sizeof a->thread_name - 1), text.ptr);
    while (a->thread_name[0] && !utf8_valid(str_from_cstr(a->thread_name)))
        a->thread_name[strlen(a->thread_name) - 1] = 0;
    app->dirty = true;
}

// A name for the thread shown; empty gives back the one from its first message.
static void slot_rename(App *app) {
    Agent *a = app->agent;
    Slot s = live(a);
    char title[96];
    slot_title(&s, title, sizeof title);
    picker_open(app, PICK_INPUT, "Rename thread (empty: from its first message)", renamed);
    if (a->thread_name[0]) editor_insert(app->win->picker.query, str_from_cstr(title));
}

// Whether an external agent is still one of the threads': one whose thread was closed is gone.
static bool acp_alive(const Agent *a, const AcpAgent *acp) {
    if (a->acp == acp) return true;
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current && a->slots.items[i].acp == acp) return true;
    return false;
}

// A sign-in the person chose that is a command: run in a terminal, where it asks what it
// needs, and the agent told when it ends.
static void login_start(App *app, AcpAgent *acp) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str command, label;
    if (acp && acp_login_take(acp, scratch.arena, &command, &label)) {
        Tab *t = terminal_run(app, str_cstr(scratch.arena, label), command, app->root, NULL);
        if (t) {
            Login login = {++a->login_mark, acp};
            terminal_mark(t, login.mark);
            array_push(&a->logins, login);
            app_set_status(app, "sign in in the terminal: the agent goes on when it ends");
        } else {
            acp_login_done(acp, false);
        }
    }
    scratch_end(scratch);
}

static void logins_tick(App *app) {
    Agent *a = app->agent;
    login_start(app, a->acp);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current) login_start(app, a->slots.items[i].acp);
    for (usize i = a->logins.len; i-- > 0;) {
        Login login = a->logins.items[i];
        int code;
        if (!terminal_ended(app, login.mark, &code)) continue;
        array_remove(&a->logins, i);
        if (acp_alive(a, login.acp)) acp_login_done(login.acp, code == 0);
        app->dirty = true;
    }
}

// The threads not shown go on: their answers come in, their tools run.
static void slots_tick(App *app) {
    Agent *a = app->agent;
    for (u32 i = 0; i < a->slots.len; i++) {
        Slot *s = &a->slots.items[i];
        if (i == a->current) continue;
        if (s->thread) ai_agent_poll(s->thread);
        if (s->acp) acp_poll(s->acp);
        const Transcript *t = slot_transcript(s);
        u64 rev = t ? t->revision : 0;
        if (rev != s->seen_revision) {
            s->seen_revision = rev;
            app->dirty = true;
        }
        if (s->thread && ai_agent_waiting(s->thread)) app->dirty = true;
    }
}

// The person sees the thread shown: the panel is out and the window is in front (a hidden
// window, which scripts drive, counts as in front).
static bool looked_at(App *app) {
    return app_side_shown(app, SIDE_AGENT) &&
           (app->opt.hidden || window_has_focus(app->win->window));
}

// The person's ai.notify_command, its words with {event}, {title}, {thread} and {project}
// replaced. It is theirs, from their own settings: a project cannot set it.
static void run_notify_command(App *app, const Slot *s, const char *event) {
    Agent *a = app->agent;
    if (!a->notify_command) return;
    ArenaMark scratch = scratch_begin(NULL);
    char title[96];
    slot_title(s, title, sizeof title);
    const char *keys[] = {"{event}", "{title}", "{thread}", "{project}"};
    const char *values[] = {event, title, s->meta.id, app->root};
    u32 n = 0;
    while (a->notify_command[n]) n++;
    char **argv = arena_alloc_n(scratch.arena, char *, n + 1);
    for (u32 i = 0; i < n; i++) {
        Str out = S("");
        for (const char *p = a->notify_command[i]; *p;) {
            bool replaced = false;
            for (usize k = 0; k < ARRAY_LEN(keys) && !replaced; k++) {
                usize len = strlen(keys[k]);
                if (strncmp(p, keys[k], len)) continue;
                out = str_fmt(scratch.arena, "%.*s%s", STR_ARG(out), values[k]);
                p += len;
                replaced = true;
            }
            if (!replaced) out = str_fmt(scratch.arena, "%.*s%c", STR_ARG(out), *p++);
        }
        argv[i] = str_cstr(scratch.arena, out);
    }
    argv[n] = NULL;
    if (!process_spawn_detached(argv, app->no_project ? NULL : app->root))
        app_set_status(app, "ai.notify_command cannot be started: %s", strerror(errno));
    scratch_end(scratch);
}

// A thread that finished or asks, said to a person who may be looking elsewhere:
// a notification while the window is not the active one, and a sound if asked for.
static void notify_tick(App *app) {
    Agent *a = app->agent;
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = slot_at(a, k);
        const void *who = s.chosen >= 0 ? (const void *)s.acp : (const void *)s.thread;
        while (a->watched.len <= k) {
            array_push(&a->watched, NULL);
            array_push(&a->watch, ((AiWatch){0}));
        }
        if (who != a->watched.items[k]) {
            a->watched.items[k] = who;
            a->watch.items[k] = (AiWatch){0};
        }
        AiNotice notice = ai_watch_step(&a->watch.items[k], who && slot_busy(&s), slot_asking(&s));
        ThreadMeta *meta = meta_at(a, k);
        if (who && slot_busy(&s)) meta->unseen = false; // at work: nothing to see yet
        if (notice == AI_NOTICE_NONE) continue;
        if (notice == AI_NOTICE_DONE && !(k == a->current && looked_at(app))) meta->unseen = true;
        {
            Slot now = slot_at(a, k);
            const Transcript *t = slot_transcript(&now);
            bool failed = t && t->notes.len && array_last(&t->notes).kind == NOTE_ERROR;
            run_notify_command(app, &now,
                               notice == AI_NOTICE_ASKING ? "asking"
                               : failed                   ? "failed"
                                                          : "done");
        }
        bool away = !window_has_focus(app->win->window);
        if (a->config.notify_sound == AI_SOUND_ALWAYS ||
            (a->config.notify_sound == AI_SOUND_WHEN_HIDDEN && away))
            window_beep(app->win->window);
        if (!a->config.notify || !away) continue;
        char title[96], body[260];
        slot_title(&s, title, sizeof title);
        const Transcript *t = slot_transcript(&s);
        const Note *last = t && t->notes.len ? &t->notes.items[t->notes.len - 1] : NULL;
        if (notice == AI_NOTICE_ASKING) {
            snprintf(body, sizeof body, "Waiting for your answer: %s",
                     s.chosen >= 0 && s.acp ? acp_question(s.acp)->title
                     : s.thread             ? ai_agent_question(s.thread)->title
                                            : "");
        } else if (last && last->kind == NOTE_ERROR) {
            usize len = 0, max = MIN((usize)last->text.len, sizeof body - 16);
            while (len < max && last->text.items[len] != '\n') len++;
            while (len > 0 && len < last->text.len && !utf8_is_boundary(last->text.items[len]))
                len--;
            snprintf(body, sizeof body, "Stopped: %.*s", (int)len, (const char *)last->text.items);
        } else {
            snprintf(body, sizeof body, "The agent has finished.");
        }
        window_notify(app->win->window, title, body);
    }
    // The count on the application's icon: the threads that want the person.
    u32 count = 0;
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = slot_at(a, k);
        count += thread_state_wants_person(slot_state(&s));
    }
    if (count != a->badge) {
        a->badge = count;
        window_set_badge(app->win->window, count);
        app->dirty = true;
    }
}

static void start_external(App *app) {
    Agent *a = app->agent;
    if (a->acp || a->chosen < 0) return;
    External *e = &a->externals.items[a->chosen];
    if (e->builtin && !e->argv) {
        // Found in PATH, downloaded before, or fetched now from its releases,
        // checked against their SHA-256.
        if (!e->installer) {
            ArenaMark scratch = scratch_begin(NULL);
            e->installer = install_start("claude-agent-acp",
                                         str_cstr(scratch.arena, config_data_dir(scratch.arena)),
                                         NULL, app->settings.download_language_servers, wake, app);
            scratch_end(scratch);
        }
        InstallState state = install_poll(e->installer, e->progress, sizeof e->progress);
        if (state != INSTALL_READY) return;
        u32 n = 0;
        char *const *cmd = install_command(e->installer);
        while (cmd[n]) n++;
        e->argv = calloc(n + 1, sizeof *e->argv);
        ASSERT(e->argv);
        for (u32 i = 0; i < n; i++) {
            e->argv[i] = strdup(cmd[i]);
            ASSERT(e->argv[i]);
        }
        e->progress[0] = 0;
    }
    a->acp = acp_start(e->name, e->argv, e->env, meta_env(app, &a->meta), NULL, wake, app);
    if (a->meta.history.notes.len || a->meta.session[0] || a->meta.held.items.len)
        acp_restore(a->acp, a->meta.session, &a->meta.history, &a->meta.held);
}

// Claude Agent being fetched: what is going on, or NULL.
static const char *installing(const Agent *a) {
    if (a->chosen < 0 || a->acp) return NULL;
    const External *e = &a->externals.items[a->chosen];
    return e->builtin && e->installer && e->progress[0] ? e->progress : NULL;
}

// Why nothing can be asked, or NULL.
static const char *unusable(const Agent *a) {
    static char why[200];
    if (a->chosen >= 0 || ai_config_usable(&a->config)) return NULL;
    if (!a->config.model[0])
        snprintf(why, sizeof why, "no model: set \"ai\": { \"model\": ... } in the settings");
    else
        snprintf(why, sizeof why, "no key: start Wye with %s in its environment",
                 a->config.api_key_env);
    return why;
}

static void clear_input(Agent *a) {
    editor_select_all(a->input);
    editor_insert(a->input, S(""));
    clear_attached(a);
    a->editing = 0;
}

// The note of the message being edited, when there is one still: the thread
// may have ended, or another agent been chosen, since editing began.
static bool editing_note(Agent *a, u32 *note) {
    const Transcript *t = transcript(a);
    u32 n = a->editing - 1;
    if (a->editing && a->chosen < 0 && a->thread && t && n < t->notes.len &&
        t->notes.items[n].kind == NOTE_USER) {
        *note = n;
        return true;
    }
    a->editing = 0;
    return false;
}

static void send(App *app) {
    Agent *a = app->agent;
    u32 edited = 0;
    bool editing = editing_note(a, &edited);
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = str_trim(rope_to_str(buf_text(a->input_buf), scratch.arena));
    // The attached text in front, in the order it was added; their names under
    // what was typed, as the transcript shows the message.
    Str attached = {0}, names = {0};
    for (usize i = 0; i < a->attached.len; i++) {
        const Attachment *at = &a->attached.items[i];
        attached = str_fmt(scratch.arena, "%.*s%s", STR_ARG(attached), at->block);
        names = str_fmt(scratch.arena, "%.*s%s%s", STR_ARG(names), i ? ", " : "", at->name);
    }
    // The files sent as themselves go before the text; one the agent does not take is named.
    AiFile files[MAX_FILES];
    u32 images = 0;
    const char *refused = NULL;
    for (usize i = 0; i < a->attached.len && images < MAX_FILES; i++) {
        const Attachment *at = &a->attached.items[i];
        if (!at->data) continue;
        files[images++] =
            (AiFile){at->mime, str_from_cstr(at->data), at->path ? at->path : at->name};
    }
    const char *why = unusable(a);
    bool was_busy = busy(a);
    if (a->meta.making) {
        app_set_status(app, "the thread's worktree is still being made");
        scratch_end(scratch);
        return;
    }
    // What the agent may have changed on disk since: its worktree is read again.
    thread_scan(app, &a->meta);
    if (editing && !typed.len && !a->attached.len) {
        app_set_status(app, "the message is empty: write it, or Escape stops editing");
    } else if (!typed.len && !a->attached.len) {
        // Nothing typed: Enter lets a queue that is held go on.
        if (was_busy || !waiting_count(a))
            app_set_status(app, was_busy ? "the agent is still working; Stop ends its turn"
                                         : "write something to send first");
        else if (!(a->chosen >= 0 ? a->acp && acp_resume(a->acp) : ai_agent_resume(a->thread)))
            app_set_status(app, "%s cannot be asked now", agent_name(a));
        else
            a->follow = true;
    } else if (why) {
        app_set_status(app, "%s", why);
    } else if (waiting_count(a) >= QUEUE_MAX) {
        app_set_status(app, "%d messages are waiting already: take one out first", QUEUE_MAX);
    } else {
        Str text = str_fmt(scratch.arena, "%.*s%.*s", STR_ARG(attached), STR_ARG(typed));
        if (a->meta.review[0])
            text = review_agent_wrap(app, a->meta.review, transcript(a), text, scratch.arena);
        Str shown = names.len ? str_fmt(scratch.arena, "%.*s%s[%.*s]", STR_ARG(typed),
                                        typed.len ? "\n" : "", STR_ARG(names))
                              : typed;
        bool sent;
        if (a->chosen >= 0) {
            start_external(app);
            if (!a->acp) {
                app_set_status(app, "%s is not ready yet: %s", agent_name(a),
                               installing(a) ? installing(a) : "starting");
                scratch_end(scratch);
                return;
            }
            for (u32 i = 0; i < images && !refused; i++)
                if (!acp_takes_file(a->acp, files[i].mime)) refused = files[i].mime;
            if (refused) {
                app_set_status(app, "%s does not take %s files: take them out to send",
                               agent_name(a), refused);
                scratch_end(scratch);
                return;
            }
            sent = acp_prompt_with(a->acp, text, shown, files, images);
            if (!sent)
                app_set_status(app, "%s: %s", agent_name(a),
                               acp_error(a->acp)[0] ? acp_error(a->acp) : "cannot be asked now");
        } else {
            if (!a->thread)
                a->thread = new_ai_thread(app, &a->thread_config, NULL, meta_env(app, &a->meta));
            for (u32 i = 0; i < images && !refused; i++)
                if (!ai_provider_takes(a->thread_config->provider, files[i].mime))
                    refused = files[i].mime;
            if (refused) {
                app_set_status(app, "%s",
                               a->thread_config->provider != AI_OPENAI
                                   ? "the model takes images and PDF files only: "
                                     "take the others out to send"
                                   : "local models get no files but text: take "
                                     "them out to send");
                scratch_end(scratch);
                return;
            }
            sent = editing ? ai_agent_resend(a->thread, edited, text, shown, files, images)
                           : ai_agent_send_with(a->thread, text, shown, files, images);
            if (sent && editing) {
                a->selected = false; // what it selected may be gone
                agent_checkpoints_forget(app, a->meta.id, edited);
            }
        }
        if (sent) {
            clear_input(a);
            a->follow = true;
            a->asked_now = true;
            if (a->follow_always) follow_set(app, true);
            u32 n = waiting_count(a);
            if (n) app_set_status(app, "queued: %u waiting for the agent's turn to end", n);
        }
    }
    scratch_end(scratch);
}

static void stop(App *app) {
    Agent *a = app->agent;
    if (a->chosen >= 0 && a->acp)
        acp_cancel(a->acp);
    else if (a->thread)
        ai_agent_stop(a->thread);
    if (waiting_count(a))
        app_set_status(app, "stopped; Enter in the empty field sends the next queued message");
}

// --- editing a message sent -------------------------------------------------------------------

// A message of the person's goes back into the field; sent again, it takes the
// place of the first, and what came after it goes. `which` is 1 + its note, or 0
// for the one the context menu was opened on, else the last one.
static void edit_message(App *app, int which) {
    Agent *a = app->agent;
    const Transcript *t = transcript(a);
    u32 note = which > 0 ? (u32)which - 1 : NO_NOTE;
    if (note == NO_NOTE && a->menu_note && t && a->menu_note - 1 < t->notes.len &&
        t->notes.items[a->menu_note - 1].kind == NOTE_USER)
        note = a->menu_note - 1;
    a->menu_note = 0;
    for (usize i = t ? t->notes.len : 0; note == NO_NOTE && i-- > 0;)
        if (t->notes.items[i].kind == NOTE_USER) note = (u32)i;
    u32 current = 0;
    bool editing = editing_note(a, &current);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("");
    if (a->chosen >= 0) {
        app_set_status(app,
                       "%s cannot take a turn back: only Wye's own agent can edit a "
                       "message sent",
                       agent_name(a));
    } else if (!t || note >= t->notes.len || t->notes.items[note].kind != NOTE_USER) {
        app_set_status(app, "no message of yours to edit");
    } else if (!editing && (buf_len(a->input_buf) || a->attached.len)) {
        app_set_status(app, "send or clear what is in the field first");
    } else if (!a->thread || !ai_agent_sent_text(a->thread, note, scratch.arena, &text)) {
        app_set_status(app, "a message with files cannot be edited: write it again");
    } else {
        // Another message instead of the one being edited: the field takes it.
        clear_input(a);
        editor_insert(a->input, text);
        a->editing = note + 1;
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_set_status(app, "editing: Enter sends it again, and what came after it goes; "
                            "Escape cancels");
    }
    scratch_end(scratch);
}

// Escape in the field: the message edited is left as it was. Otherwise Escape
// does what it does everywhere.
static void edit_cancel(App *app) {
    Agent *a = app->agent;
    u32 note;
    if (!editing_note(a, &note)) {
        app_run_action(app, "cancel");
        return;
    }
    clear_input(a);
    app_set_status(app, "editing cancelled; the thread is as it was");
}

// --- the messages waiting ---------------------------------------------------------------------

// `which` is 1 + the index of a message, or 0 for the one the action is about
// when nothing says: the first to go for sending, the last written otherwise.
static bool queue_pick(App *app, int which, bool first, u32 *index) {
    Agent *a = app->agent;
    u32 n = waiting_count(a);
    if (!n) {
        app_set_status(app, "no message is queued");
        return false;
    }
    *index = which > 0 ? (u32)which - 1 : first ? 0 : n - 1;
    return *index < n;
}

// Gives up the turn under way and sends a waiting message at once.
static void queue_send_now(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, true, &index)) return;
    // A thread restored with its queue has no agent running yet.
    if (!(a->chosen >= 0 ? a->acp && acp_send_now(a->acp, index)
                         : ai_agent_send_now(a->thread, index)))
        app_set_status(app, "%s cannot be asked now", agent_name(a));
    else
        a->follow = true;
}

static void queue_take_out(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, false, &index)) return;
    queue_remove(waiting(a), index);
    app_set_status(app, "taken out of the queue; %u left", waiting_count(a));
}

// A waiting message goes back into the field, to be changed and sent again.
// Its text is all of what was to be sent: an attached file is by now part of it.
// Its files sent as themselves become attachments again, under the names they were sent with.
static void queue_edit(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, false, &index)) return;
    const Queued *m = &waiting(a)->items.items[index];
    if (buf_len(a->input_buf) || a->attached.len) {
        app_set_status(app, "send or clear what is in the field first");
    } else {
        ArenaMark scratch = scratch_begin(NULL);
        u32 count = MIN(m->file_count, MAX_FILES);
        usize root_len = app->root ? strlen(app->root) : 0;
        for (u32 i = 0; i < count; i++) {
            // The name is the file's path, shown from the project's folder, or what it was
            // shown as (a pasted picture's).
            const char *path = m->files[i].name;
            Str shown = path ? str_from_cstr(path) : str_fmt(scratch.arena, "file %u", i + 1);
            if (root_len && shown.len > root_len + 1 && !strncmp(path, app->root, root_len) &&
                path[root_len] == '/')
                shown = str_sub(shown, root_len + 1, shown.len);
            attached_add(a, shown, S(""));
            if (path && path[0] == '/') attached_place(a, path, 0, 0);
            Attachment *at = &a->attached.items[a->attached.len - 1];
            at->data = strndup(m->files[i].data.ptr, m->files[i].data.len);
            ASSERT(at->data);
            at->mime = ai_mime_known(str_from_cstr(m->files[i].mime ? m->files[i].mime : ""));
        }
        scratch_end(scratch);
        editor_insert(a->input, m->text);
        queue_remove(waiting(a), index);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
}

static void queue_empty(App *app) {
    Agent *a = app->agent;
    u32 n = waiting_count(a);
    if (!n) {
        app_set_status(app, "no message is queued");
        return;
    }
    queue_clear(waiting(a));
    app_set_status(app, "%u queued message%s thrown away", n, n == 1 ? "" : "s");
}

// What the text of a tab from `start` to `end` is as an attachment: its name, the file with
// its lines, and the block that goes in front of the message. False when it is not text of
// one file.
static bool selection_block(App *app, Tab *t, u32 start, u32 end, Arena *arena, Str *name,
                            Str *block, const char **file, u32 *first, u32 *last) {
    // Where that is in its file, when the tab shows excerpts of several.
    u32 from = start, to = end;
    OpenDoc *od = multi_source_at(app, t, start, &from);
    OpenDoc *end_od = multi_source_at(app, t, end, &to);
    Str text = editor_text(t->ed, arena, start, end);
    if (!od || end_od != od || !text.len) return false;
    const Rope *source = buf_text(od->doc->buf);
    u32 first_row = rope_offset_to_point(source, from).row + 1;
    u32 last_row = rope_offset_to_point(source, MAX(to, from + 1) - 1).row + 1;
    Str path = app_display_path(app, od, arena);
    *block =
        str_fmt(arena, "From %.*s, lines %u to %u:\n```\n%.*s%s```\n\n", STR_ARG(path), first_row,
                last_row, STR_ARG(text), text.ptr[text.len - 1] == '\n' ? "" : "\n");
    *name = str_fmt(arena, "%.*s:%u-%u", STR_ARG(path), first_row, last_row);
    *file = od->path;
    *first = first_row;
    *last = last_row;
    return true;
}

// The selection, or the line of the cursor, with its file and lines.
static void add_selection(App *app) {
    Agent *a = app->agent;
    Tab *t = app_text_tab(app);
    if (!t) {
        app_set_status(app, "no text to add");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    SelRange sel = editor_primary(t->ed);
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 start = sel.start, end = sel.end;
    if (start == end) {
        u32 row = rope_offset_to_point(rope, start).row;
        start = rope_line_start(rope, row);
        end = rope_line_end(rope, row);
    }
    Str name, block;
    const char *file;
    u32 first, last;
    if (!selection_block(app, t, start, end, scratch.arena, &name, &block, &file, &first, &last)) {
        app_set_status(app, "select text of one file first");
    } else if (a->attached_bytes + block.len > MAX_ATTACHED) {
        app_set_status(app, "that is too much to add to one message");
    } else {
        attached_add(a, name, block);
        attached_place(a, file, first, last);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
}

void agent_note_copy(App *app, Tab *t, Str text) {
    Agent *a = app->agent;
    if (!a) return;
    copied_forget(a);
    if (!t || t->kind != TAB_TEXT || editor_sel_count(t->ed) != 1) return;
    ArenaMark scratch = scratch_begin(NULL);
    SelRange sel = editor_primary(t->ed);
    Str name, block;
    const char *file;
    // Only what is exactly one selection of one file: a line copied with nothing selected,
    // or the pieces of several cursors, has no one place to name.
    if (sel.start != sel.end &&
        str_eq(editor_text(t->ed, scratch.arena, sel.start, sel.end), text) &&
        selection_block(app, t, sel.start, sel.end, scratch.arena, &name, &block, &file,
                        &a->copied_first, &a->copied_last)) {
        a->copied_path = file ? strdup(file) : NULL;
        a->copied_text = strndup(text.ptr, text.len);
        a->copied_name = strndup(name.ptr, name.len);
        a->copied_block = strndup(block.ptr, block.len);
        ASSERT(a->copied_text && a->copied_name && a->copied_block);
    }
    scratch_end(scratch);
}

bool agent_paste_reference(App *app, Str text) {
    Agent *a = app->agent;
    if (!a) return false;
    bool plain = a->paste_plain;
    a->paste_plain = false;
    if (plain || !a->copied_text || !str_eq(str_from_cstr(a->copied_text), text)) return false;
    usize size = strlen(a->copied_block);
    if (a->attached_bytes + size > MAX_ATTACHED) return false;
    attached_add(a, str_from_cstr(a->copied_name), (Str){a->copied_block, size});
    attached_place(a, a->copied_path, a->copied_first, a->copied_last);
    app->dirty = true;
    return true;
}

// --- the model or agent to talk to ---------------------------------------------------------------

static int toggle_on(const AcpOption *o);

// Another value for one of the agent's own options, marked in the conversation.
static void set_option(App *app, u32 which, u32 k) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count || k >= opts[which].choices.count) return;
    const AcpOption *o = &opts[which];
    i32 was = o->choices.current;
    if (!acp_set_option(a->acp, o->id, o->choices.items[k].value)) {
        app_set_status(app, "%s cannot change that now", agent_name(a));
        return;
    }
    if (was < 0 || (u32)was >= o->choices.count) return;
    char what[80], text[200];
    snprintf(what, sizeof what, "opt:%s", o->id);
    int on = toggle_on(o);
    if (on >= 0)
        snprintf(text, sizeof text, "%s %s", o->name, (int)k == on ? "on" : "off");
    else
        snprintf(text, sizeof text, "%s: %s", o->name, o->choices.items[k].name);
    mark_change(app, what, o->choices.items[was].value, o->choices.items[k].value, text);
}

// Another model of the agent in use: the agent keeps the conversation.
static void set_model(App *app, u32 k) {
    Agent *a = app->agent;
    const AcpModels *m = a->acp ? acp_models(a->acp) : NULL;
    if (!m || k >= m->count || (i32)k == m->current) return;
    i32 was = m->current;
    if (!acp_set_model(a->acp, m->items[k].value)) {
        app_set_status(app, "%s cannot change its model now", agent_name(a));
        return;
    }
    app_set_status(app, "%s will use %s", agent_name(a), m->items[k].name);
    if (was < 0 || (u32)was >= m->count) return;
    char text[200];
    snprintf(text, sizeof text, "Switched to %s", m->items[k].name);
    mark_change(app, "model", m->items[was].value, m->items[k].value, text);
}

// Takes back the last change of the agent's settings, while nothing was said after it:
// the setting goes back to what it was and the mark leaves the conversation.
static void undo_change(App *app) {
    Agent *a = app->agent;
    const Transcript *t = transcript(a);
    Str what_str, before_str;
    if (!t || !transcript_last_change(t, &what_str, &before_str)) {
        app_set_status(app, "no change of the agent to undo");
        return;
    }
    // Copies: the note goes away with the change.
    char what[80], before[128];
    snprintf(what, sizeof what, "%.*s", STR_ARG(what_str));
    snprintf(before, sizeof before, "%.*s", STR_ARG(before_str));
    ToolMode mode;
    if (!strcmp(what, "mode")) {
        if (tool_mode_parse(str_from_cstr(before), &mode)) mode_set(app, mode);
    } else if (!strcmp(what, "follow")) {
        follow_set(app, !strcmp(before, "on"));
    } else if (!strcmp(what, "model")) {
        const AcpModels *m = a->acp ? acp_models(a->acp) : NULL;
        for (u32 k = 0; m && k < m->count; k++)
            if (!strcmp(m->items[k].value, before)) set_model(app, k);
    } else if (!strncmp(what, "opt:", 4)) {
        u32 count = 0;
        const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
        for (u32 i = 0; i < count; i++) {
            if (strcmp(opts[i].id, what + 4) != 0) continue;
            for (u32 k = 0; k < opts[i].choices.count; k++)
                if (!strcmp(opts[i].choices.items[k].value, before)) set_option(app, i, k);
        }
    }
    // Still there: the agent no longer offers what it had.
    t = transcript(a);
    Str still;
    if (t && transcript_last_change(t, &still, &before_str) && str_eq(still, str_from_cstr(what)))
        app_set_status(app, "%s cannot go back to that now", agent_name(a));
}

static void chosen(App *app, const PickItem *item, Str text) {
    Agent *a = app->agent;
    text = str_trim(text);
    if (item->label[0] && item->ref >= 3000) {
        set_option(app, (u32)(item->ref - 3000) / 100, (u32)(item->ref - 3000) % 100);
        return;
    }
    if (item->label[0] && item->ref >= 2000) {
        set_model(app, (u32)(item->ref - 2000));
        return;
    }
    int external = item->label[0] && item->ref >= 1000 ? (int)item->ref - 1000 : -1;
    char model[128] = "";
    if (external < 0 && item->label[0]) {
        snprintf(model, sizeof model, "%s", item->label);
        char *mark = strstr(model, "  \xe2\x9c\x93");
        if (mark) *mark = 0;
    } else if (external < 0)
        snprintf(model, sizeof model, "%.*s", (int)MIN(text.len, sizeof model - 1), text.ptr);
    if (external < 0 && !model[0]) return;
    if (external >= (int)a->externals.len) return;
    if (external == a->chosen && (external >= 0 || !strcmp(model, a->config.model))) return;
    // Another model cannot continue a conversation: what the first one thought
    // is kept in a form only it reads.
    end_thread(app);
    a->chosen = external;
    if (external >= 0) {
        start_external(app);
        if (installing(a)) app->dirty = true;
    } else {
        snprintf(a->model, sizeof a->model, "%s", model);
        snprintf(a->config.model, sizeof a->config.model, "%s", model);
    }
    app_set_status(app, "a new thread with %s", agent_name(a));
}

// One of the agent's other choices, as a list: a mark on the one in use.
static void choose_option(App *app, u32 which) {
    Agent *a = app->agent;
    u32 count;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count) return;
    const AcpOption *o = &opts[which];
    array_clear(&app->win->picker.all);
    for (u32 k = 0; k < o->choices.count; k++) {
        PickItem item = {.ref = 3000 + which * 100 + k};
        snprintf(item.label, sizeof item.label, "%s", o->choices.items[k].name);
        snprintf(item.detail, sizeof item.detail, "%s%s",
                 (i32)k == o->choices.current ? "\xe2\x9c\x93 " : "",
                 o->choices.items[k].description);
        array_push(&app->win->picker.all, item);
    }
    char title[96];
    snprintf(title, sizeof title, "%s of %s", o->name, agent_name(a));
    picker_open_list(app, title, chosen);
}

static void reasoning_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    static const char *const levels[] = {"", AI_EFFORT_LEVELS};
    if (item->ref >= ARRAY_LEN(levels)) return;
    const char *level = levels[item->ref];
    snprintf(a->config.effort, sizeof a->config.effort, "%s", level);
    if (a->thread_config)
        snprintf(a->thread_config->effort, sizeof a->thread_config->effort, "%s", level);
    app_set_status(app,
                   level[0] ? "the agent now thinks with %s effort"
                            : "the agent now thinks as its model does by default",
                   level);
    app->dirty = true;
}

// How hard Wye's agent thinks, from the thread's next request: the model's own default or a
// level, each provider sent its own form of it. Until the settings change.
void act_agent_reasoning(App *app, int unused_a, int unused_b) {
    UNUSED(unused_a);
    UNUSED(unused_b);
    Agent *a = app->agent;
    if (a->chosen >= 0) {
        app_set_status(app, "%s chooses how hard it thinks by itself", agent_name(a));
        return;
    }
    static const char *const levels[] = {"", AI_EFFORT_LEVELS};
    static const char *const details[] = {
        "what the model does by default",         "the least thinking",       "", "",
        "more than high, where the model has it", "the most the model allows"};
    const char *now = a->thread_config ? a->thread_config->effort : a->config.effort;
    array_clear(&app->win->picker.all);
    for (u32 k = 0; k < ARRAY_LEN(levels); k++) {
        PickItem item = {.ref = k};
        snprintf(item.label, sizeof item.label, "%s", k ? levels[k] : "Default");
        snprintf(item.detail, sizeof item.detail, "%s%s",
                 !strcmp(now, levels[k]) ? "\xe2\x9c\x93 " : "", details[k]);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Reasoning effort", reasoning_chosen);
}

static const char *mcp_state_text(McpState st) {
    switch (st) {
    case MCP_STARTING:
        return "starting";
    case MCP_READY:
        return "ready";
    case MCP_FAILED:
        return "failed";
    case MCP_SIGN_IN:
        return "needs a sign-in: choose it to sign in";
    case MCP_SIGNING_IN:
        return "signing in, in the browser";
    }
    return "";
}

static void mcp_server_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    bool sign_out = item->ref >= 1000;
    u32 i = sign_out ? item->ref - 1000 : item->ref;
    if (i >= a->server_count) return;
    McpServer *server = a->servers[i];
    if (sign_out) {
        mcp_sign_out(server);
        a->signin_opened[i] = 0;
        app_set_status(app, "%s: signed out", mcp_name(server));
        return;
    }
    if (mcp_state(server) == MCP_SIGN_IN) {
        mcp_sign_in(server);
        app_set_status(app, "%s: signing in", mcp_name(server));
    }
}

// The MCP servers of the settings, what each is doing and how many tools it gave; choosing one
// that waits for a sign-in starts it. With `sign_out`, choosing a remote server forgets its
// tokens instead.
static void mcp_servers_list(App *app, bool sign_out) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < a->server_count; i++) {
        McpServer *server = a->servers[i];
        if (sign_out && !mcp_is_remote(server)) continue;
        PickItem item = {.ref = sign_out ? 1000 + i : i};
        const char *why = mcp_error(server);
        snprintf(item.label, sizeof item.label, "%s: %s%s%s", mcp_name(server),
                 mcp_state_text(mcp_state(server)), why && why[0] ? " - " : "", why ? why : "");
        snprintf(item.detail, sizeof item.detail, "%s, %u tools",
                 mcp_is_remote(server) ? "remote" : "program", mcp_tool_count(server));
        array_push(&app->win->picker.all, item);
    }
    if (!app->win->picker.all.len) {
        app_set_status(app, sign_out ? "no remote MCP server in the settings"
                                     : "no MCP server in the settings (mcp_servers)");
        return;
    }
    picker_open_list(app, sign_out ? "Sign out of an MCP server" : "MCP servers",
                     mcp_server_chosen);
}

void act_mcp_servers(App *app, int sign_out, int unused) {
    UNUSED(unused);
    mcp_servers_list(app, sign_out != 0);
}

// One of the agent's own options is used: "on" and "off" flip at once, and
// the others open their list.
static void use_option(App *app, u32 which) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count) return;
    const AcpOption *o = &opts[which];
    int on = toggle_on(o);
    if (on < 0) {
        choose_option(app, which);
        return;
    }
    set_option(app, which, o->choices.current == on ? 1 - (u32)on : (u32)on);
}

static void option_picked(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->label[0]) use_option(app, item->ref);
}

// Every option of the agent in use, each with what it is set to: the way to them without
// the mouse.
static void pick_option(App *app) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || !count) {
        app_set_status(app, "%s has no options of its own", agent_name(a));
        return;
    }
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < count; i++) {
        const AcpOption *o = &opts[i];
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", o->name);
        if (o->choices.current >= 0 && (u32)o->choices.current < o->choices.count)
            snprintf(item.detail, sizeof item.detail, "%s",
                     o->choices.items[o->choices.current].name);
        array_push(&app->win->picker.all, item);
    }
    char title[96];
    snprintf(title, sizeof title, "Options of %s", agent_name(a));
    picker_open_list(app, title, option_picked);
}

// What = CHOOSE_ALL: the agent's models, Wye's, the other agents. CHOOSE_MODEL: the
// models of what is in use only, for the selector under the field.
// CHOOSE_AGENT: what to talk to, for the menu at the top of the panel.
enum { CHOOSE_ALL, CHOOSE_MODEL, CHOOSE_AGENT };

static void choose_what(App *app, int what) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    u32 current = 0;
    // The models of the agent in use first, a mark on the one in use.
    // Changing one keeps the thread.
    const AcpModels *m =
        a->chosen >= 0 && a->acp && what != CHOOSE_AGENT ? acp_models(a->acp) : NULL;
    if (what == CHOOSE_MODEL && a->chosen >= 0 && !(m && m->count)) what = CHOOSE_AGENT;
    for (u32 k = 0; m && k < m->count; k++) {
        PickItem item = {.ref = 2000 + k};
        bool now = (i32)k == m->current;
        snprintf(item.label, sizeof item.label, "%s%s", m->items[k].name,
                 now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s", m->items[k].description);
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    // Then Wye's own models, and the other agents: either starts a new thread.
    const char *models[] = {a->config.model, a->config.completion_model};
    for (u32 i = 0; i < 2 && !(what == CHOOSE_MODEL && a->chosen >= 0); i++) {
        if (!models[i][0] || (i && !strcmp(models[0], models[1]))) continue;
        PickItem item = {.ref = i};
        bool now = a->chosen < 0 && !strcmp(models[i], a->config.model);
        snprintf(item.label, sizeof item.label, "%s%s", models[i], now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s, new thread",
                 a->config.provider == AI_ANTHROPIC ? "Anthropic API"
                 : a->config.provider == AI_GEMINI  ? "Gemini API"
                                                    : "local model");
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    for (u32 i = 0; i < a->externals.len && what != CHOOSE_MODEL; i++) {
        if ((int)i == a->chosen && m && m->count) continue; // its models are above
        PickItem item = {.ref = 1000 + i};
        bool now = (int)i == a->chosen;
        snprintf(item.label, sizeof item.label, "%s%s", a->externals.items[i].name,
                 now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s",
                 a->externals.items[i].builtin ? "Claude Code, with your subscription"
                                               : "external agent");
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app,
                     what == CHOOSE_MODEL || (m && m->count) ? "Select a model..."
                                                             : "Select a model or an agent...",
                     chosen);
    app->win->picker.free_text = true;
    app->win->picker.preselect = current;
}

static void choose(App *app) {
    choose_what(app, CHOOSE_ALL);
}

// An external agent asks before it does something.
static void permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    const AcpQuestion *q = a->acp ? acp_question(a->acp) : NULL;
    a->asking = false;
    if (!q || q->request != a->asked || item->ref >= q->count) return;
    if (!strcmp(q->options[item->ref].id, "wye-always") && q->rule[0])
        keep_rule(app, str_from_cstr(q->rule));
    acp_answer(a->acp, q->options[item->ref].id);
}

// The person's answer to Wye's agent: refuse, run, or run this one and the thread's next
// commands without asking.
static void ai_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    if (item->ref == 2) {
        snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(TOOL_MODE_AUTO));
        env_apply(app, &a->meta);
        app_set_status(app, "this thread's commands now run without asking, in the sandbox");
    }
    if (item->ref == 3) {
        ArenaMark scratch = scratch_begin(NULL);
        keep_rule(app, cmdrules_suggest(scratch.arena, str_from_cstr(q->command)));
        scratch_end(scratch);
    }
    ai_agent_answer(a->thread, q->request, item->ref >= 1);
}

static void mcp_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    if (item->ref == 2) {
        for (u32 i = 0; i < a->server_count; i++)
            if (!strcmp(mcp_name(a->servers[i]), q->server))
                mcp_set_permission(a->servers[i], str_from_cstr(q->tool), MCP_ALLOW);
        app_set_status(app, "%s's %s now runs without asking, until the settings change", q->server,
                       q->tool);
    }
    ai_agent_answer(a->thread, q->request, item->ref >= 1);
}

// The person's answer about a site: deny, allow for this thread, or keep a rule.
static void site_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    ai_agent_answer(a->thread, q->request,
                    agent_web_site_chosen(app, str_from_cstr(q->site), item->ref));
}

// The question of a thread, with the choices its kind has. "Refuse" comes first: an Enter
// meant for something else must not say yes.
static void ask_ai_question(App *app, const AiQuestion *q) {
    Agent *a = app->agent;
    a->asked_ai = q->request;
    a->asking = true;
    if (q->kind == AI_ASK_IMAGE) {
        const char *choices[] = {"Refuse", "Generate"};
        app_ask(app, q->title, choices, 2, ai_permission_answer);
        return;
    }
    // What the browser asks has no "always": a script is asked once a site, a file every time.
    if (q->kind == AI_ASK_SCRIPT || q->kind == AI_ASK_UPLOAD || q->kind == AI_ASK_DOWNLOAD) {
        const char *choices[] = {"Refuse", q->kind == AI_ASK_SCRIPT   ? "Run"
                                           : q->kind == AI_ASK_UPLOAD ? "Give the File"
                                                                      : "Save"};
        app_ask(app, q->title, choices, 2, ai_permission_answer);
        return;
    }
    if (q->kind == AI_ASK_SITE) {
        const char *choices[4];
        u32 count = agent_web_site_choices(app, choices);
        app_ask(app, q->title, choices, count, site_permission_answer);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (q->kind == AI_ASK_MCP) {
        const char *always =
            str_cstr(scratch.arena, str_fmt(scratch.arena,
                                            "Allow, and run %s without asking until the "
                                            "settings change",
                                            q->tool));
        const char *choices[] = {"Refuse", "Allow", always};
        app_ask(app, q->title, choices, 3, mcp_permission_answer);
        scratch_end(scratch);
        return;
    }
    Str rule = cmdrules_suggest(scratch.arena, str_from_cstr(q->command));
    const char *always = str_cstr(scratch.arena, str_fmt(scratch.arena,
                                                         "Run, and always run \"%.*s\" in "
                                                         "this project without asking",
                                                         STR_ARG(rule)));
    const char *choices[] = {"Refuse",
                             q->unconfined ? "Run (not confined: no sandbox here)" : "Run",
                             "Run, and run this thread's commands without asking", always};
    app_ask(app, q->title, choices, q->unconfined ? 2 : rule.len ? 4 : 3, ai_permission_answer);
    scratch_end(scratch);
}

static void ai_permission_tick(App *app) {
    Agent *a = app->agent;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request) {
        if (a->asked_ai) a->asking = false;
        return;
    }
    if (a->asking && !app->win->picker.open && q->request == a->asked_ai) {
        // Closed without an answer: a no.
        a->asking = false;
        ai_agent_answer(a->thread, q->request, false);
    } else if (q->request != a->asked_ai && !app->win->picker.open) {
        ask_ai_question(app, q);
    }
}

static void app_call_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking_app = false;
    mcp_apps_answer(a->apps, a->asked_app, item->ref == 1);
}

// What the views of MCP Apps and the servers' sign-ins ask of the editor.
static void mcp_tick(App *app) {
    Agent *a = app->agent;
    if (!a->apps) return;
    mcp_apps_set_theme(a->apps, theme_is_dark(&g_theme_spec) ? "dark" : "light");
    mcp_apps_poll(a->apps);
    char url[2048];
    while (mcp_apps_next_link(a->apps, url, sizeof url)) window_open_url(app->win->window, url);
    while (mcp_apps_next_opened(a->apps, url, sizeof url))
        if (a->open_apps) window_open_url(app->win->window, url);
    if (a->thread) ai_agent_app_messages(a->thread);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current && a->slots.items[i].thread)
            ai_agent_app_messages(a->slots.items[i].thread);

    McpAppAsk ask;
    bool has_ask = mcp_apps_next_ask(a->apps, &ask);
    if (a->asking_app && (!has_ask || ask.id != a->asked_app || !app->win->picker.open)) {
        // Closed without an answer, or the view went: a no.
        a->asking_app = false;
        if (has_ask && ask.id == a->asked_app) mcp_apps_answer(a->apps, ask.id, false);
        has_ask = mcp_apps_next_ask(a->apps, &ask);
    }
    if (has_ask && !a->asking_app && !app->win->picker.open) {
        ArenaMark scratch = scratch_begin(NULL);
        const char *title =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "An app of %s calls %s: %s", ask.server,
                                            ask.tool, ask.arguments));
        const char *choices[] = {"Refuse", "Allow"};
        a->asked_app = ask.id;
        a->asking_app = true;
        app_ask(app, title, choices, 2, app_call_answer);
        scratch_end(scratch);
    }

    for (u32 i = 0; i < a->server_count; i++) {
        const char *page = mcp_sign_in_url(a->servers[i]);
        u64 hash = page && page[0] ? str_hash(str_from_cstr(page)) : 0;
        if (!hash || hash == a->signin_opened[i]) continue;
        a->signin_opened[i] = hash;
        window_open_url(app->win->window, page);
        app_set_status(app, "%s: sign in on the page opened in the browser",
                       mcp_name(a->servers[i]));
    }
}

static void permission_tick(App *app) {
    Agent *a = app->agent;
    if (a->chosen < 0) {
        ai_permission_tick(app);
        return;
    }
    const AcpQuestion *q = a->acp ? acp_question(a->acp) : NULL;
    if (!q || !q->request) {
        a->asking = false;
        return;
    }
    if (a->asking && !app->win->picker.open && q->request == a->asked) {
        // The question was closed without an answer.
        a->asking = false;
        acp_answer(a->acp, NULL);
    } else if (q->request != a->asked && !app->win->picker.open && q->count) {
        const char *choices[ACP_MAX_OPTIONS];
        char title[240];
        for (u32 i = 0; i < q->count; i++) choices[i] = q->options[i].name;
        snprintf(title, sizeof title, "%s: %s", agent_name(a), q->title);
        a->asked = q->request;
        a->asking = true;
        app_ask(app, title, choices, q->count, permission_answer);
    }
}

// --- proposed changes ----------------------------------------------------------------------

static void hunks_of(const Change *c, OpenDoc *od, Arena *arena, GitHunks *out, Str *text) {
    *text = rope_to_str(buf_text(od->doc->buf), arena);
    Str base = str_from_cstr(c->base);
    git_hunks(base, base, *text, out);
}

// Records whose file is gone, or is again as it was with no deletion or new name proposed,
// are done with.
static void settle(App *app) {
    Agent *a = app->agent;
    for (usize i = a->changes.len; i-- > 0;) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        bool same = false;
        if (od) {
            ArenaMark scratch = scratch_begin(NULL);
            same =
                str_eq(rope_to_str(buf_text(od->doc->buf), scratch.arena), str_from_cstr(c->base));
            scratch_end(scratch);
        }
        if (!od || (same && !c->deleting && !c->to)) change_remove(a, i);
    }
}

// A new file in a new folder can only be saved once the folder is there.
static void make_folders(App *app, const char *path) {
    usize root = strlen(app->root);
    if (strncmp(path, app->root, root) != 0 || path[root] != '/') return;
    char *copy = strdup(path);
    for (char *slash = strchr(copy + root + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (!os_file_info(copy).exists) os_make_dir(copy);
        *slash = '/';
    }
    free(copy);
}

// The folders above a path, made where missing. The path was confined to the thread's folder
// when it was proposed, which may be a worktree outside the project.
static bool make_parents(const char *path) {
    char *copy = strdup(path);
    bool ok = true;
    for (char *slash = strchr(copy + 1, '/'); slash && ok; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (!os_file_info(copy).exists) ok = os_make_dir(copy);
        *slash = '/';
    }
    free(copy);
    return ok;
}

// Closes one tab of the document, wherever it is. False when it has none left.
static bool close_a_tab(App *app, Pane *p, const OpenDoc *od) {
    if (!p) return false;
    if (p->split) return close_a_tab(app, p->a, od) || close_a_tab(app, p->b, od);
    for (usize i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i]->od == od) {
            app_close_tab(app, p, (u32)i, true);
            return true;
        }
    return false;
}

static Str shown_path(App *app, Arena *arena, const char *abs) {
    return project_rel_path(app->project, app->root, arena, str_from_cstr(abs));
}

// A deletion accepted: the file to the Trash, as the file tree does, and its tabs closed with
// what was proposed in them. One that was only proposed is not on disk: its tabs go.
static bool delete_now(App *app, const char *path, bool created) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = shown_path(app, scratch.arena, path);
    bool ok = created || !os_file_info(path).exists || platform_trash(path);
    if (ok) {
        OpenDoc *od = app_find_doc(app, path);
        while (od && (close_a_tab(app, app->win->root_pane, od) ||
                      close_a_tab(app, app->win->dock, od))) {
        }
        app_rescan(app);
        app_set_status(app, "moved %.*s to the Trash", STR_ARG(name));
    } else {
        app_set_status(app, "cannot move %.*s to the Trash", STR_ARG(name));
    }
    scratch_end(scratch);
    return ok;
}

// A new name accepted: the file moves on disk, as a rename in the file tree does, and its
// tabs, with what was proposed in them, follow it.
static bool rename_now(App *app, const char *from, const char *to, bool created) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = shown_path(app, scratch.arena, to);
    bool on_disk = !created && os_file_info(from).exists, ok = false;
    if (os_file_info(to).exists) {
        app_set_status(app, "cannot rename: %.*s exists", STR_ARG(name));
    } else if (!make_parents(to)) {
        app_set_status(app, "cannot rename: the folders of %.*s cannot be made", STR_ARG(name));
    } else {
        if (on_disk) lspx_will_rename(app, from, to, false);
        if (on_disk && rename(from, to) != 0) {
            app_set_status(app, "cannot rename: %s", strerror(errno));
        } else {
            if (on_disk) lspx_did_rename(app, from, to, false);
            app_path_renamed(app, from, to);
            app_rescan(app);
            app_set_status(app, "renamed to %.*s", STR_ARG(name));
            ok = true;
        }
    }
    scratch_end(scratch);
    return ok;
}

// Accepts or rejects the deletion or the new name proposed for change `index`. A deletion
// accepted takes the record away; the others keep it for the edits it may still have. False
// when it could not be done.
static bool decide_file(App *app, usize index, bool accept) {
    Agent *a = app->agent;
    Change *c = &a->changes.items[index];
    a->review_stale = true;
    if (c->deleting) {
        if (!accept) {
            c->deleting = false;
            app_set_status(app, "rejected; the file stays");
            return true;
        }
        if (!delete_now(app, c->path, c->created)) return false;
        change_remove(a, index);
        return true;
    }
    if (accept && !rename_now(app, c->path, c->to, c->created)) return false;
    if (accept) {
        free(c->path);
        c->path = c->to;
    } else {
        free(c->to);
        app_set_status(app, "rejected; the file keeps its name");
    }
    c->to = NULL;
    return true;
}

static bool match_review(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return t->kind == TAB_TEXT && t->od->multi && t->od->title &&
           !strcmp(t->od->title, REVIEW_TITLE);
}
static Tab *review_tab(App *app) {
    return app_find_tab(app, false, match_review, NULL);
}

// The header of a file proposed for deletion or a new name says so: "src/a.c  deleted",
// "src/a.c → src/b.c". The others are the view's own.
static bool review_header(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                          f32 y) {
    App *app = user;
    const MultiBuffer *m = view->od->multi;
    if (!m || !multi_count(m)) return false;
    Excerpt ex = multi_excerpt(m, (u32)MAX(multi_excerpt_at(m, offset), 0));
    OpenDoc *od = ex.owner;
    if (offset + 1 != ex.start || ex.gap != GAP_FILE || !od || !od->path) return false;
    Change *c = change_for(app->agent, od->path);
    if (!c || (!c->deleting && !c->to)) return false;
    FontMetrics fm = fontset_metrics(fonts);
    RectF area = view->area;
    f32 right = area.x + area.w, base = y + fm.baseline;
    gfx_rect(r, (RectF){area.x, y, area.w, fm.line_height}, g_theme.panel);
    const char *from = c->path, *to = c->to ? c->to : "";
    u32 skip = view->path_skip;
    if (skip && strlen(from) > skip && from[skip - 1] == '/') from += skip;
    if (skip && strlen(to) > skip && to[skip - 1] == '/') to += skip;
    f32 x = draw_text(r, fonts, str_from_cstr(from), area.x + px(app, 10), base, g_theme.text,
                      area.x, right);
    if (c->deleting) {
        draw_text(r, fonts, S("  deleted"), x, base, g_theme.bad, area.x, right);
    } else {
        x = draw_text(r, fonts, S(" \xe2\x86\x92 "), x, base, g_theme.dim, area.x, right);
        draw_text(r, fonts, str_from_cstr(to), x, base, g_theme.good, area.x, right);
    }
    return true;
}

// Whether a change at (index, row) comes at or after where the review is to jump.
static bool after_jump(const Agent *a, usize index, u32 row) {
    return index > a->jump_index || (index == a->jump_index && row >= a->jump_row);
}

static void review_build(App *app, Tab *t) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    u32 at = 0;
    OpenDoc *was = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
    Buffer *was_buf = was ? was->doc->buf : NULL;
    f64 scroll = t->view.target_y;
    a->review_hooks = (ViewHooks){.user = app, .gap_row = review_header};
    t->view.hooks = &a->review_hooks;
    multi_clear(t->od->multi);
    u32 hunks = 0, files = 0;
    // Where to jump: a row of a file, or the first excerpt of a file (a deletion's lines are
    // not a place of the file the cursor can be put at).
    Buffer *jump_buf = NULL, *first_buf = NULL;
    u32 jump_row = 0, first_row = 0;
    OpenDoc *jump_whole = NULL, *first_whole = NULL;
    for (usize i = 0; i < a->changes.len; i++) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        if (!od) continue;
        multi_hold(t->od, od);
        u32 rows = rope_line_count(buf_text(od->doc->buf));
        bool found = jump_buf || jump_whole;
        if (c->deleting) {
            // The whole file in red: it goes, whatever was proposed in it before.
            // Up to its last line: not the empty one after a final line break.
            const Rope *all = buf_text(od->doc->buf);
            u32 last = rows - 1 - (rows > 1 && rope_line_start(all, rows - 1) == rope_len(all));
            multi_add(t->od->multi, od->doc->buf, od, 0, last, GAP_FILE, EXCERPT_DELETED);
            hunks++, files++;
            if (!first_buf && !first_whole) first_whole = od;
            if (!found && after_jump(a, i, 0)) jump_whole = od;
            continue;
        }
        GitHunks hs = {0};
        Str text;
        hunks_of(c, od, scratch.arena, &hs, &text);
        // A file that is all new ends with its last line, not with the row after it.
        if (hs.len == 1 && !c->base[0]) rows = MIN(rows, hs.items[0].row + hs.items[0].count);
        if (c->to && !hs.len) {
            // A new name alone: the header says it, over the first lines.
            multi_add(t->od->multi, od->doc->buf, od, 0, MIN(rows - 1, 2), GAP_FILE, EXCERPT_TEXT);
            if (!first_buf && !first_whole) first_buf = od->doc->buf, first_row = 0;
            if (!found && after_jump(a, i, 0)) jump_buf = od->doc->buf, jump_row = 0;
        }
        hunks += git_add_changes(t->od->multi, od, str_from_cstr(c->base), hs.items, hs.len, rows);
        hunks += c->to != NULL;
        files += hs.len > 0 || c->to;
        for (usize k = 0; k < hs.len; k++) {
            u32 row = hs.items[k].row;
            if (!first_buf && !first_whole) first_buf = od->doc->buf, first_row = row;
            if (jump_buf || jump_whole || !after_jump(a, i, row)) continue;
            jump_buf = od->doc->buf;
            jump_row = row;
        }
        array_free(&hs);
    }
    u32 back;
    if (a->jump && !jump_buf && !jump_whole)
        jump_buf = first_buf, jump_row = first_row, jump_whole = first_whole;
    if (a->jump && jump_whole) {
        for (u32 k = 0; k < multi_count(t->od->multi); k++)
            if (multi_excerpt(t->od->multi, k).owner == jump_whole) {
                editor_set_cursor(t->ed, multi_excerpt(t->od->multi, k).start);
                break;
            }
    } else if (a->jump && jump_buf) {
        const Rope *rope = buf_text(jump_buf);
        u32 offset = rope_line_start(rope, MIN(jump_row, rope_line_count(rope) - 1));
        if (multi_from_source(t->od->multi, jump_buf, offset, &back))
            editor_set_cursor(t->ed, back);
    } else if (was_buf && multi_from_source(t->od->multi, was_buf, at, &back)) {
        editor_set_cursor(t->ed, back);
        t->view.target_y = t->view.scroll_y = scroll;
    } else if (multi_count(t->od->multi)) {
        editor_set_cursor(t->ed, multi_excerpt(t->od->multi, 0).start);
    }
    a->jump = false;
    app_set_status(app, hunks ? "%u proposed change%s in %u file%s" : "no proposed changes left",
                   hunks, hunks == 1 ? "" : "s", files, files == 1 ? "" : "s");
    scratch_end(scratch);
    app->dirty = true;
}

static void agent_review_open(App *app) {
    Agent *a = app->agent;
    settle(app);
    if (!a->changes.len) {
        app_set_status(app, "no proposed changes to review");
        return;
    }
    Tab *t = review_tab(app);
    if (t)
        app_reveal_tab(app, t);
    else
        multi_tab_new(app, REVIEW_TITLE);
    a->review_stale = a->jump = true;
    a->jump_index = a->jump_row = 0;
    app->win->focus = FOCUS_EDITOR;
}

// The proposed change the cursor is in: in the review, or in the file itself. In a file
// proposed for deletion that is the deletion; elsewhere a hunk, else the file's new name.
static void resolve_here(App *app, bool accept) {
    Agent *a = app->agent;
    Tab *t = app_text_tab(app);
    u32 at = 0;
    OpenDoc *od = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    Change *c = od && od->path ? change_for(a, od->path) : NULL;
    if (!c) {
        app_set_status(app, "no proposed change here");
        return;
    }
    usize index = (usize)(c - a->changes.items);
    if (c->deleting) {
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = 0;
        usize before = a->changes.len;
        decide_file(app, index, accept);
        settle(app);
        if (a->changes.len < before) a->jump_row = 0;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *now = buf_text(od->doc->buf);
    u32 row = rope_offset_to_point(now, at).row;
    GitHunks hs = {0};
    Str text;
    hunks_of(c, od, scratch.arena, &hs, &text);
    const GitHunk *h = NULL;
    for (usize i = 0; i < hs.len && !h; i++)
        if (row >= hs.items[i].row && row < hs.items[i].row + MAX(hs.items[i].count, 1))
            h = &hs.items[i];
    if (!h && c->to) {
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = 0;
        decide_file(app, index, accept);
        settle(app);
    } else if (!h) {
        app_set_status(app, "no proposed change here");
    } else {
        Str base = str_from_cstr(c->base);
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = h->row;
        if (accept) {
            char *next = strdup(
                str_cstr(scratch.arena, git_stage_hunk(scratch.arena, base, base, text, *h, true)));
            free(c->base);
            c->base = next;
            if (c->created) make_folders(app, c->path);
            localhist_label(app, "Agent change accepted");
            app_set_status(app, "accepted; the file is saved when you save it");
        } else {
            Rope old = rope_from_str(base);
            u32 x = rope_line_start(&old, h->old_row),
                y = rope_line_start(&old, h->old_row + h->old_count);
            Replacement r = {rope_line_start(now, h->row), rope_line_start(now, h->row + h->count),
                             str_sub(base, x, y)};
            app_edit_doc(app, od, &r, 1);
            rope_free(&old);
            app_set_status(app, "rejected; Cmd+Z in the file brings the change back");
        }
        // When the file is done with, the next one takes its place in the list.
        usize before = a->changes.len;
        settle(app);
        if (a->changes.len < before) a->jump_row = 0;
        a->review_stale = true;
    }
    array_free(&hs);
    scratch_end(scratch);
}

static void resolve_all(App *app, bool accept) {
    Agent *a = app->agent;
    settle(app);
    u32 files = (u32)a->changes.len, failed = 0;
    // From the last: a deletion accepted takes its record away.
    for (usize i = a->changes.len; i-- > 0;) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        if (!accept) {
            u32 at, end;
            if (od) set_text(app, od, str_from_cstr(c->base), &at, &end);
            change_remove(a, i);
            continue;
        }
        bool deleting = c->deleting;
        if ((c->deleting || c->to) && !decide_file(app, i, true)) {
            failed++; // kept, to be tried again
            continue;
        }
        if (deleting) continue;
        c = &a->changes.items[i];
        if (c->created) make_folders(app, c->path);
        change_remove(a, i);
    }
    a->review_stale = true;
    if (files && accept) localhist_label(app, "Agent changes accepted");
    if (!files)
        app_set_status(app, "no proposed changes");
    else if (failed)
        app_set_status(app, "%u file%s could not be deleted or renamed; the rest is accepted",
                       failed, failed == 1 ? "" : "s");
    else
        app_set_status(app,
                       accept ? "accepted the changes in %u file%s; save to write them"
                              : "rejected the changes in %u file%s",
                       files, files == 1 ? "" : "s");
}

// --- inline completions --------------------------------------------------------------------

static bool tab_alive(App *app, Tab *t) {
    return app_tab_open(app, t, false);
}

bool agent_ghost_shown(App *app) {
    return app->agent && app->agent->ghost.text != NULL;
}

void agent_inlays_replaced(App *app, Tab *t) {
    if (app->agent && app->agent->ghost.tab == t) app->agent->ghost.stale = true;
}

static void ghost_drop(App *app) {
    Ghost *g = &app->agent->ghost;
    if (!g->text) return;
    if (tab_alive(app, g->tab) && editor_buffer(g->tab->ed) == g->buf) {
        dmap_set_inlays(editor_display(g->tab->ed), NULL, 0);
        g->tab->hint_last = 0; // the language server's hints are asked for again
    }
    free(g->text);
    g->text = NULL;
    g->tab = NULL;
    app->dirty = true;
}

static void ghost_cancel(Ghost *g) {
    if (g->call) model_call_free(g->call);
    g->call = NULL;
}

// What is left of the suggestion after what was typed of it, or NULL when
// the text no longer leads to it.
static const char *ghost_rest(App *app, Tab *t, u32 *at) {
    Ghost *g = &app->agent->ghost;
    if (t != g->tab || editor_buffer(t->ed) != g->buf) return NULL;
    u32 start = buf_anchor_offset(g->buf, g->start), head = sel_head(editor_primary(t->ed));
    usize len = strlen(g->text);
    if (head < start || head - start >= len) return NULL;
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = editor_text(t->ed, scratch.arena, start, head);
    bool leads = typed.len == head - start && !memcmp(typed.ptr, g->text, typed.len);
    scratch_end(scratch);
    *at = head;
    return leads ? g->text + (head - start) : NULL;
}

static void ghost_show(App *app, Tab *t, const char *rest, u32 at) {
    Ghost *g = &app->agent->ghost;
    InlaySpec in = {at, str_from_cstr(rest)};
    dmap_set_inlays(editor_display(t->ed), &in, 1);
    g->shown_at = at;
    g->stale = false;
    app->dirty = true;
}

// Whether the file's text may go to the provider: a file of the project that
// its ignore rules do not leave out.
static bool ghost_allowed(App *app, Tab *t) {
    Agent *a = app->agent;
    if (!t->od->path || app->no_project) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *why = NULL;
    Str rel = str_from_cstr(t->od->path), text;
    bool exists, ok = tool_resolve(app->root, rel, scratch.arena, &why) != NULL &&
                      tool_file_text(&a->env, t->od->path, scratch.arena, &text, &exists) == NULL;
    scratch_end(scratch);
    return ok;
}

static void ghost_ask(App *app, Tab *t) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    if (!ghost_allowed(app, t)) return;
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 len = rope_len(rope), head = sel_head(editor_primary(t->ed));
    // Whole lines before, and nothing after the end of a line the cursor is not at.
    u32 from = head > GHOST_BEFORE ? head - GHOST_BEFORE : 0;
    if (from) from = rope_line_start(rope, rope_offset_to_point(rope, from).row + 1);
    from = MIN(from, head);
    u32 to = MIN(len, head + GHOST_AFTER);
    if (to < len) to = MAX(head, rope_line_start(rope, rope_offset_to_point(rope, to).row));
    Str before = editor_text(t->ed, scratch.arena, from, head);
    Str after = editor_text(t->ed, scratch.arena, head, to);
    Str path = app_display_path(app, t->od, scratch.arena);
    Str system = S("You complete text in an editor. The message is a part of a file, with the "
                   "marker <|cursor|> where the cursor is. Answer with only the text to insert at "
                   "the cursor, at most the rest of that line: no explanation, no code fence, and "
                   "nothing that is already before the cursor. Answer with nothing at all when "
                   "nothing fits.");
    AiConversation conv = {0};
    AiMessage *m = ai_add_message(&conv, false);
    ai_add_block(m, AI_TEXT,
                 str_fmt(scratch.arena, "File: %.*s\n\n%.*s<|cursor|>%.*s", STR_ARG(path),
                         STR_ARG(before), STR_ARG(after)),
                 S(""), S(""), false);
    AiRequest r = {.config = &a->config,
                   .model = a->config.completion_model,
                   .system = system,
                   .conversation = &conv,
                   .max_tokens = 256,
                   .completion = true};
    g->call = model_call_start(&r, wake, app);
    g->call_tab = t;
    g->call_edits = buf_text_edit_count(editor_buffer(t->ed));
    g->call_head = head;
    ai_conversation_free(&conv);
    scratch_end(scratch);
}

// The answer, made into one line that can be shown and inserted.
static void ghost_answer(App *app, Tab *t) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    ModelStream *s = model_call_stream(g->call);
    const char *error = model_call_error(g->call);
    if (error) {
        g->quiet_until_ns = app->now_ns + GHOST_QUIET_NS;
        app_set_status(app, "inline completions paused for a minute: %s", error);
        ghost_cancel(g);
        return;
    }
    ByteBuf out = {0};
    for (usize i = 0; i < s->message.blocks.len; i++) {
        const AiBlock *b = &s->message.blocks.items[i];
        if (b->kind == AI_TEXT) array_append(&out, (const u8 *)b->text, strlen(b->text));
    }
    Str text = {(const char *)out.items, out.len};
    if (str_starts_with(text, S("```"))) { // a fence in spite of what was asked
        usize eol = MIN(str_find_char(text, '\n'), text.len);
        text = str_sub(text, MIN(eol + 1, text.len), text.len);
    }
    text = str_sub(text, 0, MIN(str_find_char(text, '\n'), text.len));
    while (text.len && (text.ptr[text.len - 1] == ' ' || text.ptr[text.len - 1] == '\r'))
        text.len--;
    bool fine = text.len > 0 && text.len <= GHOST_MAX && utf8_valid(text) &&
                str_find(text, S("<|cursor|>")) == STR_NPOS;
    for (usize i = 0; fine && i < text.len; i++)
        if ((u8)text.ptr[i] < 0x20 || text.ptr[i] == 0x7f) fine = text.ptr[i] == '\t';
    ghost_cancel(g);
    if (fine) {
        ghost_drop(app);
        g->text = strndup(text.ptr, text.len);
        for (char *c = g->text; *c; c++)
            if (*c == '\t') *c = ' ';
        g->tab = t;
        g->buf = editor_buffer(t->ed);
        g->start = buf_anchor_at(g->buf, sel_head(editor_primary(t->ed)), BIAS_LEFT);
        ghost_show(app, t, g->text, sel_head(editor_primary(t->ed)));
    }
    array_free(&out);
}

static bool completions_usable(const Agent *a) {
    return a->completions && a->config.completion_model[0] && ai_config_usable(&a->config);
}

static void ghost_tick(App *app) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    Tab *t = app->win->focus == FOCUS_EDITOR && !app->win->picker.open && !app->win->ctx.open
                 ? app_text_tab(app)
                 : NULL;
    if (t && (t->od->multi || t->od->title || editor_sel_count(t->ed) != 1 ||
              editor_primary(t->ed).start != editor_primary(t->ed).end || app->assist.menu.open ||
              !completions_usable(a) || predict_enabled(app)))
        t = NULL;
    if (g->text) {
        u32 at = 0;
        const char *rest = t ? ghost_rest(app, t, &at) : NULL;
        if (!rest)
            ghost_drop(app);
        else if (g->stale || at != g->shown_at)
            ghost_show(app, t, rest, at);
    }
    usize edits = t ? buf_text_edit_count(editor_buffer(t->ed)) : 0;
    u32 head = t ? sel_head(editor_primary(t->ed)) : 0;
    if (g->call) {
        if (t != g->call_tab || edits != g->call_edits || head != g->call_head)
            ghost_cancel(g);
        else if (!model_call_poll(g->call))
            ghost_answer(app, t);
    }
    if (!t || t != g->watch) {
        g->watch = t;
        g->edits = edits;
        g->head = head;
        g->armed = false;
        return;
    }
    if (edits != g->edits) {
        // Typing, as long as it is not the suggestion being typed out.
        g->armed = !g->text;
        g->since = app->now_ns;
    } else if (head != g->head) {
        g->armed = false;
    }
    g->edits = edits;
    g->head = head;
    if (g->armed && !g->call && !g->text && app->now_ns - g->since >= GHOST_REST_NS &&
        app->now_ns >= g->quiet_until_ns) {
        g->armed = false;
        ghost_ask(app, t);
    }
}

static void ghost_accept(App *app) {
    Ghost *g = &app->agent->ghost;
    Tab *t = app_text_tab(app);
    u32 at = 0;
    const char *rest = g->text && t ? ghost_rest(app, t, &at) : NULL;
    if (!rest) {
        ghost_drop(app);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = str_dup(scratch.arena, str_from_cstr(rest));
    ghost_drop(app);
    editor_insert(t->ed, text);
    scratch_end(scratch);
    // Not the start of another one: the next comes after the next typing.
    g->watch = t;
    g->edits = buf_text_edit_count(editor_buffer(t->ed));
    g->head = sel_head(editor_primary(t->ed));
    g->armed = false;
}

// --- once per loop ---------------------------------------------------------------------------

// Whether an event may be the person doing something in the editors while the agent is
// followed: a key or text that goes to them, a click or the wheel anywhere but in the
// agent's panel, a list or a menu. agent_acted, once the event is handled, says whether it was.
bool agent_input(App *app, const Event *ev) {
    Agent *a = app->agent;
    if (!a) return false;
    a->asked_now = false;
    if (!a->following) return false;
    if (ev->kind == EV_KEY_DOWN || ev->kind == EV_TEXT) return app->win->focus == FOCUS_EDITOR;
    if (ev->kind != EV_MOUSE_DOWN && ev->kind != EV_SCROLL) return false;
    SideDock *under = app_dock_at(app, ev->x, ev->y);
    return !(under && under->side == SIDE_AGENT) && !app->win->picker.open && !app->win->ctx.open;
}

// The event agent_input spoke of has been handled. Following the agent ends, as following
// somebody in a shared project does, unless the event went elsewhere after all: it opened a
// list to choose from, took the keyboard to a panel, or asked the agent something (Resolve
// with Agent above a conflict, a selection sent to it).
void agent_acted(App *app) {
    Agent *a = app->agent;
    if (!a->following || a->asked_now || app->win->focus != FOCUS_EDITOR || app->win->picker.open)
        return;
    follow_set(app, false);
}

// A thread that finished, failed or waits for the person is announced once, by its title.
static void announce_state(App *app, u32 k) {
    ThreadMeta *m = meta_at(app->agent, k);
    Slot s = slot_at(app->agent, k);
    ThreadState now = slot_state(&s);
    // The thread on screen is never unseen: from work to idle is its answer having come.
    if (now == THREAD_IDLE && m->said_state == THREAD_WORKING) now = THREAD_DONE;
    if (now == m->said_state) return;
    char title[96];
    slot_title(&s, title, sizeof title);
    if (now == THREAD_DONE)
        app_announcef(app, ANNOUNCE_AGENT, "%s: answer finished", title);
    else if (now == THREAD_FAILED)
        app_announcef(app, ANNOUNCE_AGENT, "%s: failed", title);
    else if (now == THREAD_ASKING)
        app_announcef(app, ANNOUNCE_AGENT, "%s: waiting for permission", title);
    m->said_state = (u8)now;
}

void agent_tick(App *app) {
    Agent *a = app->agent;
    a->env.root = app->root;
    a->env.project = app->project;
    for (u32 i = 0; i < a->server_count; i++) mcp_poll(a->servers[i]);
    if (a->thread) ai_agent_poll(a->thread);
    // Not while its worktree is being made: it would start in the project's folder.
    // A thread kept from an earlier run starts its agent when it is shown, not at its
    // first message: the models and options to choose from are the agent's to tell.
    if (a->chosen >= 0 && !a->acp && !a->meta.making &&
        (a->externals.items[a->chosen].installer || app_side_shown(app, SIDE_AGENT))) {
        char before[96];
        snprintf(before, sizeof before, "%s", a->externals.items[a->chosen].progress);
        start_external(app);
        if (a->acp || strcmp(before, a->externals.items[a->chosen].progress) != 0)
            app->dirty = true;
    }
    if (a->acp) acp_poll(a->acp);
    slots_tick(app);
    delegations_tick(app);
    logins_tick(app);
    permission_tick(app);
    mcp_tick(app);
    notify_tick(app);
    agent_browser_tick(app);
    // Threads in the project's folder see its files as they are now; one in a worktree takes
    // its new scan when idle, its tools reading the old one until then.
    for (u32 k = 0; k < a->slots.len; k++) {
        ThreadMeta *m = meta_at(a, k);
        if (!m->root[0] && m->env) {
            m->env->root = app->root;
            m->env->project = app->project;
        }
        env_apply(app, m);
        Slot s = slot_at(a, k);
        if (m->next_project && !slot_busy(&s)) {
            project_snapshot_free(m->project);
            m->project = m->next_project;
            m->next_project = NULL;
            if (m->env) m->env->project = m->project;
        }
        // A thread from an earlier run in a worktree: its files are read once.
        if (m->root[0] && !m->project && !m->next_project && !m->scanning && !m->making)
            thread_scan(app, m);
    }
    if (a->meta.unseen && looked_at(app)) {
        a->meta.unseen = false;
        app->dirty = true;
    }
    for (u32 k = 0; k < a->slots.len; k++) announce_state(app, k);
    threads_tick(app);
    const Transcript *t = transcript(a);
    if (t != a->seen || (t && t->revision != a->seen_revision)) {
        a->seen = t;
        a->seen_revision = t ? t->revision : 0;
        app->dirty = true;
    }
    // Waiting to try again is not something anything wakes the loop for.
    if (a->thread && ai_agent_waiting(a->thread)) app->dirty = true;
    // The working marks move by themselves.
    if (agent_activity(app) == AGENT_WORKING && spin_step(app) != a->spin_step) {
        a->spin_step = spin_step(app);
        app->dirty = true;
    }
    if (a->review_stale) {
        Tab *review = review_tab(app);
        a->review_stale = false;
        settle(app);
        if (review) review_build(app, review);
        a->review_stale = false;
        marks_settle(app);
        app->dirty = true;
    }
    // Once the agent has finished, what changes on disk is no longer its doing.
    if (a->wrote_path[0] && !busy(a)) a->wrote_path[0] = 0;
    ghost_tick(app);
}

// --- the panel -------------------------------------------------------------------------------

static u32 cell_width(u32 cp) {
    if (cp < 0x1100) return 1;
    return (cp <= 0x115f || (cp >= 0x2e80 && cp <= 0xa4cf) || (cp >= 0xac00 && cp <= 0xd7a3) ||
            (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe30 && cp <= 0xfe4f) ||
            (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0x1f300 && cp <= 0x1faff) ||
            (cp >= 0x20000 && cp <= 0x3fffd))
               ? 2
               : 1;
}

// Breaks text into rows of at most `cols` cells, at spaces where there are any.
static void wrap(Agent *a, Str text, u32 cols, u8 kind, u8 status, u32 note) {
    while (text.len && (text.ptr[text.len - 1] == '\n' || text.ptr[text.len - 1] == ' '))
        text.len--;
    bool first = true;
    usize at = 0;
    do {
        usize eol = at;
        while (eol < text.len && text.ptr[eol] != '\n') eol++;
        usize p = at;
        do {
            usize q = p, space = 0;
            u32 col = 0;
            while (q < eol) {
                u32 cp;
                bool valid;
                u32 n = utf8_decode((const u8 *)text.ptr + q, eol - q, &cp, &valid);
                u32 w = cell_width(cp);
                if (col + w > cols && q > p) break;
                if (cp == ' ') space = q + 1;
                col += w;
                q += MAX(n, 1);
            }
            if (q < eol && space > p) q = space;
            Row row = {.text = str_sub(text, p, q),
                       .kind = kind,
                       .status = status,
                       .first = first,
                       .note = note,
                       .offset = (u32)p};
            array_push(&a->rows, row);
            first = false;
            p = q;
        } while (p < eol);
        at = eol + 1;
    } while (at <= text.len && text.len);
}

static Str hint_text(const Agent *a, Arena *arena, int *which) {
    const char *why = unusable(a);
    if (why) {
        *which = 1;
        return str_fmt(arena,
                       "%s.\n\nKeys are never written in the settings. With the 1Password "
                       "CLI:\n\nop run --env-file=.env.tpl -- wye .\n\nwhere .env.tpl holds a "
                       "reference such as\n%s=op://Company/Anthropic/api-key\n\nSee "
                       "documentation/ai-agent.md.",
                       why, a->config.api_key_env);
    }
    *which = a->chosen >= 0 ? 2 : 3;
    if (a->chosen >= 0)
        return S("Ask the agent for something. It is a program of its own: what it reads of the "
                 "project, and where it sends it, is up to it. What it writes becomes proposed "
                 "changes to review.");
    HttpUrl url = {0};
    http_parse_url(str_from_cstr(a->config.base_url), &url);
    return str_fmt(arena,
                   "Ask about this project, or for a change to it.\n\nThe agent lists, reads and "
                   "searches the project's files (not the ignored ones); what it reads is sent "
                   "to %s. It runs no commands. Its edits are proposals: review them, then save.",
                   url.host[0] ? url.host : "the provider");
}

// Where pasted pictures are kept: beside the project's threads, or in the data
// folder when there is no project. image_path looks there for their names.
static Str pasted_dir(App *app, Arena *arena) {
    Agent *a = app->agent;
    return a->threads_dir ? str_fmt(arena, "%s/images", a->threads_dir)
                          : str_fmt(arena, "%.*s/images", STR_ARG(config_data_dir(arena)));
}

// The file of an image a message names, when it is one that can be shown:
// a path in the project or a whole one, never an address to fetch; or a
// picture that was pasted, by the name agent_paste_image gave it.
static const char *image_path(App *app, Arena *arena, Str src) {
    if (str_starts_with(src, S("file://"))) src = str_sub(src, 7, src.len);
    if (!src.len || str_find(src, S("://")) != STR_NPOS || str_starts_with(src, S("data:")))
        return NULL;
    char *path = src.ptr[0] == '/'
                     ? str_cstr(arena, src)
                     : str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(src)));
    FileInfo info = os_file_info(path);
    if (!info.exists && thread_image_name_valid(src)) {
        path = str_cstr(arena,
                        str_fmt(arena, "%.*s/%.*s", STR_ARG(pasted_dir(app, arena)), STR_ARG(src)));
        info = os_file_info(path);
    }
    bool picture = preview_is_image(path) || str_ends_with(str_from_cstr(path), S(".svg"));
    return picture && info.exists && !info.is_dir ? path : NULL;
}

// The rows of a picture that is ready, as high as it is; false when it is not.
static bool image_rows(App *app, Str src, Row row, u32 cols, u32 *offset) {
    Agent *a = app->agent;
    const char *path = image_path(app, a->rows_arena, src);
    const Image *im = path ? image_get(app, path) : NULL;
    if (!im || im->state != IMAGE_READY || im->w <= 0 || im->h <= 0) return false;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 w = MIN(roundf((f32)im->w / (f32)MAX(im->density, 1) * app->win->scale),
                (f32)cols * m.space_width);
    f32 h = w * (f32)im->h / (f32)im->w, most = IMAGE_ROWS * m.line_height;
    if (h > most) {
        w *= most / h;
        h = most;
    }
    u32 count = (u32)MAX(ceilf(h / MAX(m.line_height, 1)), 1);
    row.text = S("");
    row.runs = NULL;
    row.run_count = 0;
    row.image = path;
    row.image_w = roundf(w);
    row.image_h = roundf(h);
    for (u32 k = 0; k < count; k++) {
        row.image_row = k;
        row.offset = (*offset)++;
        array_push(&a->rows, row);
        row.first = false;
    }
    return true;
}

// Whether a line of a diff was added or removed: its first character, the
// line being the one of the code that holds byte `at`.
static i8 diff_mark(Str code, u32 at) {
    usize start = MIN((usize)at, code.len);
    while (start > 0 && code.ptr[start - 1] != '\n') start--;
    char c = start < code.len ? code.ptr[start] : 0;
    return c == '+' ? 1 : c == '-' ? -1 : 0;
}

// The rows of a text read as Markdown, after those already laid out of the same
// note: `row` carries what they share and whether the next is the note's first,
// `offset` where they begin in what the note's rows show.
static void rich_rows(App *app, Str text, u32 cols, Row *template, u32 *offset_io) {
    Agent *a = app->agent;
    Arena *arena = a->rows_arena;
    MdCells c = {0};
    markdown_cells(arena, text, cols, &c);
    u8 **styles = arena_alloc_n(arena, u8 *, MAX(c.codes.len, 1));
    for (usize k = 0; k < c.codes.len; k++) {
        Str code = c.codes.items[k].text;
        styles[k] = arena_push_zero(arena, code.len + 1, 1);
        markdown_code_styles(app, c.codes.items[k].language, code, styles[k]);
    }
    u32 offset = *offset_io;
    Row row = *template;
    for (usize i = 0; i < c.rows.len; i++) {
        const MdCellRow *r = &c.rows.items[i];
        row.md_kind = r->kind;
        row.join = r->join;
        if (r->kind == MDC_IMAGE && r->join == MDC_NEW_LINE &&
            image_rows(app, r->src, row, cols, &offset)) {
            // The picture stands for its description, however many rows that took.
            while (i + 1 < c.rows.len && c.rows.items[i + 1].kind == MDC_IMAGE &&
                   c.rows.items[i + 1].join != MDC_NEW_LINE)
                i++;
            row.first = false;
            continue;
        }
        row.text = r->text;
        row.offset = offset;
        row.pad = r->pad;
        row.runs = r->runs;
        row.run_count = r->run_count;
        row.styles = r->kind == MDC_CODE ? styles[r->code] + r->code_at : NULL;
        row.code = r->kind == MDC_CODE ? c.codes.items[r->code].text : (Str){0};
        row.diff = r->kind == MDC_CODE && str_eq(c.codes.items[r->code].language, S("diff"))
                       ? diff_mark(c.codes.items[r->code].text, r->code_at)
                       : 0;
        array_push(&a->rows, row);
        row.first = false;
        offset += (u32)r->text.len + 1;
    }
    // An answer that has no text yet is still a place in the conversation.
    if (row.first) {
        row.text = S("");
        row.offset = offset++;
        array_push(&a->rows, row);
        row.first = false;
    }
    template->first = row.first;
    *offset_io = offset;
    markdown_cells_free(&c);
}

// The file an attachment's name is of, as a whole path, when it is one on disk; NULL for
// a name that is no file ("now", a thread, an address).
static const char *attached_file(App *app, Arena *arena, Str name) {
    if (!name.len || str_find(name, S("://")) != STR_NPOS || (name.ptr[0] != '/' && !app->root))
        return NULL;
    const char *path = name.ptr[0] == '/'
                           ? str_cstr(arena, name)
                           : str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(name)));
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir ? path : NULL;
}

// "a.c:12-30", the name of lines attached: the file's name and the lines. False for any other.
static bool lines_name(Str name, Str *file, u32 *first, u32 *last) {
    usize colon = name.len;
    while (colon > 0 && name.ptr[colon - 1] != ':') colon--;
    if (colon < 2) return false;
    u32 n[2] = {0, 0}, k = 0;
    bool digits = false;
    for (usize i = colon; i < name.len; i++) {
        char c = name.ptr[i];
        if (c >= '0' && c <= '9' && n[k] < 100000000) {
            n[k] = n[k] * 10 + (u32)(c - '0');
            digits = true;
        } else if (c == '-' && k == 0 && digits) {
            k = 1;
            digits = false;
        } else {
            return false;
        }
    }
    if (k != 1 || !digits || !n[0] || n[1] < n[0]) return false;
    *file = str_sub(name, 0, colon - 1);
    *first = n[0];
    *last = n[1];
    return true;
}

// The card of a file that went with a message without a picture: its rows, CARD_ROWS of
// them; false when the name is of no file on disk.
static bool card_rows(App *app, Str name, Row row, u32 *offset) {
    Agent *a = app->agent;
    Arena *arena = a->rows_arena;
    Str file = name;
    if (str_ends_with(file, S(" (by path)"))) file = str_sub(file, 0, file.len - 10);
    FileCard *card = arena_alloc_n(arena, FileCard, 1);
    *card = (FileCard){.path = attached_file(app, arena, file)};
    if (!card->path && lines_name(file, &file, &card->first, &card->last))
        card->path = attached_file(app, arena, file);
    if (!card->path) return false;
    const char *slash = strrchr(card->path, '/');
    card->name = str_from_cstr(slash ? slash + 1 : card->path);
    if (card->first) {
        card->detail = card->first == card->last
                           ? str_fmt(arena, "line %u", card->first)
                           : str_fmt(arena, "lines %u to %u", card->first, card->last);
    } else {
        u64 bytes = os_file_info(card->path).size;
        Str size = bytes < KB(1)   ? str_fmt(arena, "%llu bytes", (unsigned long long)bytes)
                   : bytes < MB(1) ? str_fmt(arena, "%llu KB", (unsigned long long)(bytes / 1024))
                                   : str_fmt(arena, "%.1f MB", (double)bytes / (double)MB(1));
        const char *dot = strrchr(card->name.ptr, '.');
        Str kind = dot && dot != card->name.ptr ? str_from_cstr(dot + 1) : S("");
        char *upper = str_cstr(arena, kind);
        for (char *c = upper; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
        card->detail = kind.len ? str_fmt(arena, "%s \xc2\xb7 %.*s", upper, STR_ARG(size)) : size;
    }
    row.text = S("");
    row.runs = NULL;
    row.run_count = 0;
    row.card = card;
    for (u32 k = 0; k < CARD_ROWS; k++) {
        row.card_row = k;
        row.offset = (*offset)++;
        array_push(&a->rows, row);
        row.first = false;
    }
    return true;
}

// What a message of the person's carried, under it. send() ends what the transcript shows
// of a message with the names of what was attached, as "[a.png, notes.txt]": each of them
// that is an image on disk is drawn, each other file on disk is a card with its icon, name
// and size; the rest stay names only, their text having gone with the message.
static void attached_rows(App *app, Str text, u32 cols, Row *template, u32 *offset) {
    usize start = text.len;
    while (start > 0 && text.ptr[start - 1] != '\n') start--;
    Str line = str_sub(text, start, text.len);
    if (line.len < 3 || line.ptr[0] != '[' || line.ptr[line.len - 1] != ']') return;
    line = str_sub(line, 1, line.len - 1);
    while (line.len) {
        usize comma = str_find(line, S(", "));
        Str name = comma == STR_NPOS ? line : str_sub(line, 0, comma);
        line = comma == STR_NPOS ? S("") : str_sub(line, comma + 2, line.len);
        if (image_rows(app, name, *template, cols, offset) ||
            card_rows(app, name, *template, offset))
            template->first = false;
    }
}

// --- when -----------------------------------------------------------------------------------

static void local_time(i64 ms, struct tm *out) {
    time_t s = (time_t)(ms / 1000);
    if (!localtime_r(&s, out)) *out = (struct tm){.tm_mday = 1, .tm_year = 70};
}

// A local day, as a number that grows by one each day.
static i64 local_day(i64 ms) {
    struct tm tm;
    local_time(ms, &tm);
    return (i64)(tm.tm_year + 1900) * 400 + tm.tm_yday;
}

// "14:32", or "14:32:05".
static void clock_text(i64 ms, bool seconds, char *out, usize cap) {
    struct tm tm;
    local_time(ms, &tm);
    if (seconds)
        snprintf(out, cap, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    else
        snprintf(out, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

// "Wednesday 16 December 2026, 14:32:05": what a mark says under the pointer.
static void full_time(i64 ms, char *out, usize cap) {
    struct tm tm, epoch = {.tm_year = -1900};
    local_time(ms, &tm);
    char day[64], clock[16];
    // Against a today that is no day, when_day names the day in full, with its year.
    when_day(&tm, &epoch, day, sizeof day);
    clock_text(ms, true, clock, sizeof clock);
    snprintf(out, cap, "%s, %s", day, clock);
}

// What the end of the turn begun by the person's message at `user` says: "14:33 · 41 s".
static bool turn_text(const Transcript *t, usize user, char *out, usize cap, i64 *start, i64 *end) {
    if (!transcript_turn(t, user, start, end)) return false;
    char clock[16], length[32];
    clock_text(*end, false, clock, sizeof clock);
    when_length(*end - *start, length, sizeof length);
    snprintf(out, cap, "%s \xc2\xb7 %s", clock, length);
    return true;
}

// The mark at the end of the turn begun at note `user`, if it has a time.
static void turn_row(Agent *a, const Transcript *t, usize user) {
    char text[64];
    i64 start, end;
    if (!turn_text(t, user, text, sizeof text, &start, &end)) return;
    Row row = {.text = str_dup(a->rows_arena, str_from_cstr(text)),
               .kind = ROW_TURN,
               .first = true,
               .note = NO_NOTE,
               .when = end,
               .since = start};
    array_push(&a->rows, row);
}

static u64 note_hash(const Note *n) {
    Str text = {(const char *)n->text.items, n->text.len};
    Str detail = {(const char *)n->detail.items, n->detail.len};
    return str_hash(text) * 31 + str_hash(detail);
}

static void layout_rows(App *app, u32 cols) {
    Agent *a = app->agent;
    const Transcript *t = transcript(a);
    bool is_busy = busy(a), empty = !t || !t->notes.len;
    int hint = 0;
    ArenaMark scratch = scratch_begin(NULL);
    static char hint_buf[1200];
    Str hint_str = S("");
    if (empty) {
        hint_str = hint_text(a, scratch.arena, &hint);
        snprintf(hint_buf, sizeof hint_buf, "%.*s", STR_ARG(hint_str));
    }
    scratch_end(scratch);
    u64 proposals = a->meta.review[0] ? review_agent_revision(app) : 0;
    u64 plan = a->meta.plan_revision * 2 + plan_open_now(app, is_busy);
    i64 today = local_day(os_wall_ms());
    bool same = a->rows_arena && t == a->rows_of && cols == a->rows_cols && hint == a->rows_hint &&
                app->image_revision == a->rows_images && proposals == a->rows_proposals &&
                today == a->rows_day && plan == a->rows_plan;
    if (same && (!t || t->revision == a->rows_revision) && is_busy == a->rows_busy && a->rows.len)
        return;
    a->rows_of = t;
    a->rows_revision = t ? t->revision : 0;
    a->rows_cols = cols;
    a->rows_hint = hint;
    a->rows_busy = is_busy;
    a->rows_images = app->image_revision;
    a->rows_proposals = proposals;
    a->rows_plan = plan;
    a->rows_day = today;
    if (!a->rows_arena) a->rows_arena = arena_new(0);
    if (!same) {
        array_clear(&a->rows);
        array_clear(&a->laid);
        arena_clear(a->rows_arena);
        a->note_rows = 0;
    }
    // An answer arrives a few words at a time: the notes before the first one
    // that changed keep their rows.
    usize keep = 0;
    for (; t && keep < a->laid.len && keep < t->notes.len; keep++) {
        const Note *n = &t->notes.items[keep];
        const Laid *l = &a->laid.items[keep];
        if (l->text != n->text.items || l->kind != n->kind || l->status != n->status ||
            l->hash != note_hash(n))
            break;
    }
    if (keep < a->laid.len) {
        a->rows.len = a->laid.items[keep].rows;
        arena_reset_to(a->laid.items[keep].mark);
        a->laid.len = keep;
    } else {
        a->rows.len = MIN(a->rows.len, a->note_rows);
    }
    if (empty && !a->rows.len) wrap(a, str_from_cstr(hint_buf), cols, ROW_HINT, 0, NO_NOTE);
    // The latest moment of the notes before, and the person's last message: the marks of time
    // are between notes.
    i64 last_time = 0;
    usize last_user = NO_NOTE;
    for (usize i = 0; t && i < keep; i++) {
        const Note *n = &t->notes.items[i];
        last_time = MAX(last_time, MAX(n->at, n->until));
        if (n->kind == NOTE_USER) last_user = i;
    }
    for (usize i = keep; t && i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        bool tool = n->kind == NOTE_TOOL, user = n->kind == NOTE_USER;
        Str text = {(const char *)n->text.items, n->text.len};
        Laid laid = {n->text.items, note_hash(n), (u8)n->kind,
                     (u8)n->status, a->rows.len,  arena_mark(a->rows_arena)};
        array_push(&a->laid, laid);
        // Calls follow each other closely; everything else gets some air, and
        // the person's messages more: each one starts a turn, and its frame
        // needs a blank row above to stand in.
        Row blank = {.blank = true, .note = NO_NOTE};
        // The turn before a message of the person's ends under its last note.
        if (user && last_user != NO_NOTE) turn_row(a, t, last_user);
        if (i && !(tool && t->notes.items[i - 1].kind == NOTE_TOOL)) array_push(&a->rows, blank);
        // The day above the first note of each, and a long silence as a break of its own.
        if (n->at > 0) {
            char when[96] = "";
            if (!last_time || local_day(last_time) != local_day(n->at)) {
                struct tm day, now;
                local_time(n->at, &day);
                local_time(os_wall_ms(), &now);
                when_day(&day, &now, when, sizeof when);
            } else if (n->at - last_time >= PAUSE_MS) {
                when_length(n->at - last_time, when, sizeof when);
                snprintf(when + strlen(when), sizeof when - strlen(when), " later");
            }
            if (when[0]) {
                Row mark = {.text = str_dup(a->rows_arena, str_from_cstr(when)),
                            .kind = ROW_DAY,
                            .first = true,
                            .note = NO_NOTE,
                            .when = n->at,
                            .since = last_time};
                array_push(&a->rows, mark);
                array_push(&a->rows, blank);
            }
        }
        last_time = MAX(last_time, MAX(n->at, n->until));
        if (user) last_user = i;
        if (user) array_push(&a->rows, blank);
        if (note_is_change(n)) {
            usize from = a->rows.len;
            wrap(a, text, cols, NOTE_INFO, 0, (u32)i);
            for (usize k = from; k < a->rows.len; k++) a->rows.items[k].change = true;
            continue;
        }
        u32 width = tool && cols > 6 ? cols - 3 : user && cols > 10 ? cols - 2 : cols;
        // Everything is read as Markdown, the person's messages too; under a
        // call, what it produced and the changes it made.
        Row row = {.kind = (u8)n->kind,
                   .status = (u8)n->status,
                   .first = true,
                   .note = (u32)i,
                   .rich = true};
        u32 offset = 0;
        // In a thread about a review, the comments the agent proposes become cards.
        if (n->kind == NOTE_ASSISTANT && a->meta.review[0])
            text = review_agent_markdown(app, a->meta.id, (u32)i, text,
                                         is_busy && i + 1 == t->notes.len, a->rows_arena);
        rich_rows(app, text, width, &row, &offset);
        if (user) attached_rows(app, text, width, &row, &offset);
        // The video of a browser's session, as a card while its file is there.
        if (n->kind == NOTE_INFO && str_starts_with(text, S(RECORDED_LINE)) &&
            card_rows(app, str_sub(text, sizeof RECORDED_LINE - 1, text.len), row, &offset))
            row.first = false;
        if (tool && n->detail.len)
            rich_rows(app, (Str){(const char *)n->detail.items, n->detail.len}, width, &row,
                      &offset);
        // The plan the call wrote, as a card the person comments on.
        if (tool && n->id[0] && a->meta.plan.text && !strcmp(n->id, a->meta.plan.call))
            rich_rows(app,
                      agent_plan_card(&a->meta.plan, a->rows_arena, plan_open_now(app, is_busy),
                                      delegation_offered(app, &a->meta)),
                      width, &row, &offset);
    }
    a->note_rows = a->rows.len;
    if (!is_busy && t && last_user != NO_NOTE) turn_row(a, t, last_user);
    if (is_busy) {
        Row blank = {.blank = true, .note = NO_NOTE};
        array_push(&a->rows, blank);
        wrap(a, S("Working..."), cols, ROW_BUSY, 0, NO_NOTE);
    }
}

// The row of the agent's note under (x, y) that says when the note began: its first. -1 when
// the pointer is on none, on a message of the person's (its time is above its frame) or on a
// note without a time.
static i32 timed_row_at(Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y) || a->row_h <= 0) return -1;
    f64 at = floor(((f64)y - a->list.y + floor(a->scroll)) / a->row_h);
    if (at < 0 || at >= (f64)a->rows.len) return -1;
    usize i = (usize)at;
    const Transcript *t = transcript(a);
    u32 note = a->rows.items[i].note;
    if (!t || note == NO_NOTE || note >= t->notes.len || a->rows.items[i].blank) return -1;
    const Note *n = &t->notes.items[note];
    if (n->kind == NOTE_USER || note_is_change(n) || n->at <= 0) return -1;
    while (i > 0 && a->rows.items[i - 1].note == note && !a->rows.items[i - 1].blank) i--;
    return (i32)i;
}

// --- selecting and copying the conversation ----------------------------------------------------

// The row's text as the transcript has it now: the rows may be older than its
// last change, so their own pointers are not followed.
static Str row_text(Agent *a, const Row *row) {
    const Transcript *t = transcript(a);
    if (row->rich) return row->text; // the panel's own, as old as the rows
    if (!t || row->note >= t->notes.len) return S("");
    const Note *n = &t->notes.items[row->note];
    Str all = {(const char *)n->text.items, n->text.len};
    usize start = MIN((usize)row->offset, all.len);
    return str_sub(all, start, MIN(start + row->text.len, all.len));
}

// The byte of a row nearest to dx points from its left edge, as the row is drawn.
static u32 offset_in_row(App *app, Str text, f32 dx) {
    ArenaMark scratch = scratch_begin(NULL);
    char *line = str_cstr(scratch.arena, text);
    for (char *c = line; *c; c++)
        if (*c == '\t') *c = ' ';
    usize at = 0;
    f32 before = 0;
    while (at < text.len) {
        u32 cp;
        bool valid;
        u32 n = MAX(utf8_decode((const u8 *)line + at, text.len - at, &cp, &valid), 1);
        f32 after = text_width(app->win->fonts, (Str){line, at + n});
        if (dx < (before + after) * 0.5f) break;
        at += n;
        before = after;
    }
    scratch_end(scratch);
    return (u32)at;
}

// The code block on screen under (x, y), by its place in the last frame; -1 for none.
static int code_block_at(const Agent *a, f32 x, f32 y) {
    for (u32 i = 0; i < a->code_blocks_shown; i++)
        if (rect_contains(a->code_blocks[i].rect, x, y)) return (int)i;
    return -1;
}

static f32 flat_width(App *app, const char *label, bool dropdown);

// Whether a row is the mark of a change that can still be taken back: Undo is beside it.
static bool change_undoable(Agent *a, const Row *row) {
    const Transcript *t = transcript(a);
    return row->change && row->first && t && (usize)row->note + 1 == t->notes.len;
}

// Where the text of a change's mark starts: it stands in the middle of the conversation's
// width, with Undo after it while it can be taken back.
static f32 change_left(App *app, const Row *row, f32 *width) {
    Agent *a = app->agent;
    f32 w = text_width(app->win->fonts, row_text(a, row));
    if (change_undoable(a, row)) w += px(app, 6) + flat_width(app, "Undo", false);
    f32 room = a->list.x + a->list.w - (a->rows_x - a->list.x) - a->rows_x;
    if (width) *width = w;
    return a->rows_x + roundf(MAX((room - w) * 0.5f, 0));
}

// The place in the conversation under (x, y). With `near`, a point off the text
// gives the closest place, as a drag wants; without, false.
static bool point_at(App *app, f32 x, f32 y, bool near, TranscriptPoint *out) {
    Agent *a = app->agent;
    if (!a->rows.len || a->row_h <= 0 || (!near && !rect_contains(a->list, x, y))) return false;
    i64 i = (i64)floor(((f64)(y - a->list.y) + floor(a->scroll)) / a->row_h);
    i64 count = (i64)a->rows.len;
    if (i < 0 || i >= count) {
        if (!near) return false;
        x = i < 0 ? -1e9f : 1e9f;
        i = i < 0 ? 0 : count - 1;
    }
    const Row *row = &a->rows.items[i];
    if (row->note == NO_NOTE) {
        if (!near) return false;
        // A blank line or "Working...": the end of the note before, or the start of the next.
        for (i64 k = i; k-- > 0;) {
            const Row *r = &a->rows.items[k];
            if (r->note == NO_NOTE) continue;
            *out = (TranscriptPoint){r->note, r->offset + (u32)row_text(a, r).len};
            return true;
        }
        for (i64 k = i + 1; k < count; k++) {
            const Row *r = &a->rows.items[k];
            if (r->note == NO_NOTE) continue;
            *out = (TranscriptPoint){r->note, r->offset};
            return true;
        }
        return false;
    }
    f32 left = row->change ? change_left(app, row, NULL)
                           : a->rows_x + (row->kind == NOTE_TOOL   ? a->rows_indent
                                          : row->kind == NOTE_USER ? a->user_indent
                                                                   : 0);
    *out =
        (TranscriptPoint){row->note, row->offset + offset_in_row(app, row_text(a, row), x - left)};
    return true;
}

static bool is_word_byte(u8 c) {
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

// The row of a note that holds a place of it; NULL when none does.
static const Row *row_of_point(const Agent *a, TranscriptPoint p) {
    const Row *found = NULL;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *r = &a->rows.items[i];
        if (r->note != p.note || r->offset > p.offset) continue;
        if (p.offset <= r->offset + r->text.len) return r;
        found = r;
    }
    return found;
}

// Where a link of the conversation leads: a page, or a file of the project.
static void follow_link(App *app, const char *href) {
    Str h = str_from_cstr(href);
    if (str_starts_with(h, S("wye-plan:"))) {
        plan_link(app, str_sub(h, 9, h.len));
        return;
    }
    if (str_starts_with(h, S("wye-proposal:"))) {
        if (app->agent->meta.review[0])
            review_agent_link(app, app->agent->meta.review, app->agent->meta.id, h);
        return;
    }
    if (str_starts_with(h, S("file://"))) {
        h = str_sub(h, 7, h.len);
    } else if (str_find(h, S("://")) != STR_NPOS || str_starts_with(h, S("mailto:"))) {
        window_open_url(app->win->window, href);
        return;
    }
    h = str_sub(h, 0, MIN(str_find_char(h, '#'), h.len));
    if (!h.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path =
        h.ptr[0] == '/'
            ? str_cstr(scratch.arena, h)
            : str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(h)));
    FileInfo info = os_file_info(path);
    if (info.exists && !info.is_dir)
        app_open_path(app, path);
    else
        app_set_status(app, "%.*s does not exist", STR_ARG(h));
    scratch_end(scratch);
}

static void list_press(App *app, const Event *ev) {
    Agent *a = app->agent;
    TranscriptPoint p;
    const Transcript *t = transcript(a);
    a->link[0] = 0;
    // The rows are from the last frame: an answer may have been taken back since.
    if (!t || !point_at(app, ev->x, ev->y, false, &p) || p.note >= t->notes.len) {
        a->selected = false;
        return;
    }
    a->selecting = true;
    if ((ev->mods & MOD_SHIFT) && a->selected && a->sel_of == transcript(a)) {
        a->sel_head = p;
        return;
    }
    a->sel_of = transcript(a);
    a->sel_anchor = a->sel_head = p;
    a->selected = true;
    // The rows are the panel's text: places are in what they show.
    const Row *row = row_of_point(a, p);
    if (!row) return;
    Str text = row->text;
    u32 at = MIN(p.offset - row->offset, (u32)text.len);
    if (ev->clicks == 1) {
        // A link is followed if the button comes up where it went down.
        for (u32 k = 0; k < row->run_count; k++) {
            const MdCellRun *run = &row->runs[k];
            if ((run->flags & MDC_LINK) && at >= run->from && at < run->to && run->href.len)
                snprintf(a->link, sizeof a->link, "%.*s", STR_ARG(run->href));
        }
    } else if (ev->clicks == 2) {
        // The word under the pointer.
        u32 from = at, to = at;
        while (from > 0 && is_word_byte((u8)text.ptr[from - 1])) from--;
        while (to < text.len && is_word_byte((u8)text.ptr[to])) to++;
        a->sel_anchor.offset = row->offset + from;
        a->sel_head.offset = row->offset + to;
        a->selecting = false;
    } else {
        // The whole message, or call.
        u32 end = 0;
        for (usize i = 0; i < a->rows.len; i++)
            if (a->rows.items[i].note == p.note)
                end = a->rows.items[i].offset + (u32)a->rows.items[i].text.len;
        a->sel_anchor.offset = 0;
        a->sel_head.offset = end;
        a->selecting = false;
    }
}

bool agent_panel_drag(App *app, f32 x, f32 y) {
    Agent *a = app->agent;
    if (!a) return false;
    if (a->tab_pressed) {
        f32 dx = x - a->tab_x0, dy = y - a->tab_y0;
        if (!a->tab_moving && dx * dx + dy * dy < px(app, 6) * px(app, 6)) return false;
        a->tab_moving = true;
        a->tab_x = x;
        a->tab_y = y;
        return true;
    }
    if (!a->selecting) return false;
    // Past the edge of the list it scrolls, a line per move.
    if (y < a->list.y) {
        a->scroll -= a->row_h;
        a->follow = false;
    } else if (y > a->list.y + a->list.h) {
        a->scroll += a->row_h;
    }
    TranscriptPoint p;
    if (point_at(app, x, y, true, &p)) a->sel_head = p;
    return true;
}

void agent_panel_release(App *app) {
    Agent *a = app->agent;
    if (!a) return;
    u32 before;
    if (tab_drop_before(a, a->tab_x, a->tab_y, &before))
        slot_move(app, a->current, before > a->current ? before - 1 : before);
    if (a->tab_moving) app->dirty = true;
    a->tab_pressed = a->tab_moving = false;
    if (!a->selecting) return;
    a->selecting = false;
    if (a->sel_anchor.note == a->sel_head.note && a->sel_anchor.offset == a->sel_head.offset) {
        a->selected = false;
        if (a->link[0]) follow_link(app, a->link);
    }
    a->link[0] = 0;
}

static void copy_text(App *app, Str text, const char *what) {
    if (!text.len) {
        app_set_status(app, "nothing to copy");
    } else if (!clipboard_set(text)) {
        app_set_status(app, "the clipboard did not take it");
    } else {
        u32 lines = 1;
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        app_set_status(app, "copied %s (%u line%s)", what, lines, lines == 1 ? "" : "s");
    }
}

// What the rows show between two places, as the copy of a page would give it:
// wrapped lines whole again, notes apart as transcript_text puts them.
static Str shown_text(const Agent *a, const Transcript *t, Arena *arena, TranscriptPoint lo,
                      TranscriptPoint hi) {
    if (hi.note < lo.note || (hi.note == lo.note && hi.offset < lo.offset)) {
        TranscriptPoint swap = lo;
        lo = hi;
        hi = swap;
    }
    ByteBuf out = {0};
    u32 last_note = NO_NOTE;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *r = &a->rows.items[i];
        if (r->note == NO_NOTE || r->note < lo.note || r->note > hi.note) continue;
        u32 start = r->offset, end = r->offset + (u32)r->text.len;
        u32 s0 = r->note == lo.note ? MAX(lo.offset, start) : start;
        u32 s1 = r->note == hi.note ? MIN(hi.offset, end) : end;
        if (s0 > end || s1 < s0 || (r->note == hi.note && hi.offset < start)) continue;
        if (last_note != NO_NOTE && last_note != r->note) {
            bool tools = r->note < t->notes.len && last_note < t->notes.len &&
                         t->notes.items[r->note].kind == NOTE_TOOL &&
                         t->notes.items[last_note].kind == NOTE_TOOL;
            usize gap = tools ? 1 : 2;
            array_append(&out, (const u8 *)"\n\n", gap);
        } else if (last_note == r->note) {
            if (r->join == MDC_NEW_LINE) array_push(&out, '\n');
            if (r->join == MDC_AFTER_SPACE) array_push(&out, ' ');
        }
        // The indentation of a wrapped line is not part of it.
        if (last_note == r->note && r->join != MDC_NEW_LINE) s0 = MAX(s0, start + r->pad);
        if (s1 > s0) array_append(&out, (const u8 *)r->text.ptr + (s0 - start), s1 - s0);
        last_note = r->note;
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

// Copies what is selected of the conversation; false when nothing is.
static bool copy_selection(App *app) {
    Agent *a = app->agent;
    const Transcript *t = transcript(a);
    if (!a->selected || !t || t != a->sel_of) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = shown_text(a, t, scratch.arena, a->sel_anchor, a->sel_head);
    if (text.len) copy_text(app, text, "the selection");
    scratch_end(scratch);
    return text.len > 0;
}

// The message the context menu was opened on, or else the agent's last answer.
static void copy_message(App *app) {
    Agent *a = app->agent;
    const Transcript *t = transcript(a);
    u32 note = a->menu_note ? a->menu_note - 1 : NO_NOTE;
    a->menu_note = 0;
    for (usize i = t ? t->notes.len : 0; note == NO_NOTE && i-- > 0;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT) note = (u32)i;
    if (!t || note >= t->notes.len) {
        app_set_status(app, "no message to copy");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    copy_text(app,
              transcript_text(t, scratch.arena, (TranscriptPoint){note, 0},
                              (TranscriptPoint){note, UINT32_MAX}),
              "the message");
    scratch_end(scratch);
}

// The code of a block, without its fences: block `which` on screen (from 1) as its button
// asks; else the one the context menu was opened on; else the last block of the agent's last
// answer.
static void copy_code(App *app, int which) {
    Agent *a = app->agent;
    u32 on_screen = which > 0 ? (u32)which : a->menu_code;
    bool from_button = which > 0;
    a->menu_code = 0;
    if (on_screen && on_screen <= a->code_blocks_shown) {
        Str code = a->code_blocks[on_screen - 1].code;
        copy_text(app, code, "the code block");
        if (from_button) {
            a->code_copied_ns = app->now_ns;
            a->code_copied = code.ptr;
        }
        app->dirty = true;
        return;
    }
    const Transcript *t = transcript(a);
    ArenaMark scratch = scratch_begin(NULL);
    Str found = {0};
    for (usize i = t ? t->notes.len : 0; i-- > 0;) {
        if (t->notes.items[i].kind != NOTE_ASSISTANT) continue;
        MdBlocks blocks = {0};
        const ByteBuf *said = &t->notes.items[i].text;
        markdown_parse(scratch.arena, (Str){(const char *)said->items, said->len}, &blocks);
        for (usize k = blocks.len; !found.ptr && k-- > 0;)
            if (blocks.items[k].kind == MD_CODE_BLOCK) found = blocks.items[k].code;
        array_free(&blocks);
        break; // the last answer only
    }
    if (found.ptr)
        copy_text(app, found, "the code block");
    else
        app_set_status(app, "the agent's last answer has no code block");
    scratch_end(scratch);
}

static void copy_thread(App *app) {
    const Transcript *t = transcript(app->agent);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = t ? transcript_markdown(t, scratch.arena) : S("");
    if (!text.len)
        app_set_status(app, "the thread is empty");
    else
        copy_text(app, text, "the thread");
    scratch_end(scratch);
}

// 950, 12.3k, 1.2M
static void count_text(char *out, usize cap, u64 n) {
    if (n < 1000)
        snprintf(out, cap, "%llu", (unsigned long long)n);
    else if (n < 1000000)
        snprintf(out, cap, "%.*fk", n < 10000 ? 1 : 0, (f64)n / 1e3);
    else
        snprintf(out, cap, "%.1fM", (f64)n / 1e6);
}

// The rules file Wye Agent quotes for a thread working in `root`, or "": named again after a
// scan of the project, and at most every two seconds otherwise, as the file may come and go.
static const char *rules_shown(App *app, const char *root) {
    Agent *a = app->agent;
    if (!a->project_rules || app->no_project) return "";
    if (strcmp(root, a->rules_root) != 0 || a->rules_project != (void *)app->project ||
        !a->rules_ns || app->now_ns - a->rules_ns > 2000000000ull) {
        const char *name = rules_find(root);
        snprintf(a->rules_file, sizeof a->rules_file, "%s", name ? name : "");
        snprintf(a->rules_root, sizeof a->rules_root, "%s", root);
        a->rules_project = (void *)app->project;
        a->rules_ns = MAX(app->now_ns, 1);
    }
    return a->rules_file;
}

// The tokens of the thread and the speed of the answers, or "" while there are none.
static void usage_text(const Agent *a, char *out, usize cap) {
    AiUsage u = {0};
    out[0] = 0;
    if (a->chosen >= 0 && a->acp)
        acp_stats(a->acp, &u);
    else if (a->chosen < 0 && a->thread)
        ai_agent_stats(a->thread, &u);
    else
        return;
    char n[32];
    usize len = 0;
#define PUT(...) len += (usize)snprintf(out + len, len < cap ? cap - len : 0, __VA_ARGS__)
    if (u.input || u.cache_read || u.cache_write) {
        count_text(n, sizeof n, u.input + u.cache_read + u.cache_write);
        PUT("in %s", n);
        if (u.cache_read) {
            count_text(n, sizeof n, u.cache_read);
            PUT(" (%s cached)", n);
        }
    }
    if (u.output) {
        count_text(n, sizeof n, u.output);
        PUT("%sout %s%s", len ? " \xc2\xb7 " : "", u.output_estimated ? "~" : "", n);
    }
    if (u.rate > 0) PUT("%s%s%.0f tok/s", len ? " \xc2\xb7 " : "", u.estimated ? "~" : "", u.rate);
    if (u.context && u.window) {
        char w[32];
        count_text(n, sizeof n, u.context);
        count_text(w, sizeof w, u.window);
        PUT("%sctx %s/%s", len ? " \xc2\xb7 " : "", n, w);
    }
    if (u.cost > 0)
        PUT("%s%s%.2f", len ? " \xc2\xb7 " : "",
            !strcmp(u.currency, "USD") || !u.currency[0] ? "$" : u.currency, u.cost);
#undef PUT
    if (len >= cap) out[cap - 1] = 0;
}

static void button(App *app, RectF box, const char *label, bool strong) {
    ui_button(app, box, str_from_cstr(label), strong ? UI_BUTTON_PRIMARY : UI_BUTTON_OUTLINE, 0);
}

// An option of two choices, On and Off: which one is "on", or -1 when it is another kind.
static int toggle_on(const AcpOption *o) {
    if (o->choices.count != 2) return -1;
    const char *a0 = o->choices.items[0].name, *a1 = o->choices.items[1].name;
    if (!strcasecmp(a0, "on") && !strcasecmp(a1, "off")) return 0;
    if (!strcasecmp(a0, "off") && !strcasecmp(a1, "on")) return 1;
    return -1;
}

// The on/off controls that show as an icon instead of their name: Wye's own Follow, and the
// options of agents whose id or name holds one of these words. The others keep their name.
static const struct {
    const char *word;
    UiIcon icon;
} k_toggle_icons[] = {
    {"follow", UI_FOLLOW},    // a sight: the editors keep the agent in view
    {"fast", UI_BOLT},        // a bolt: quicker answers
    {"ultracode", UI_AGENTS}, // one agent over several: work handed out to many
};

static bool holds_word(const char *text, const char *word) {
    usize n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n)) return true;
    return false;
}

// The icon of an on/off control, by its id and name; -1 when it has none.
static int toggle_icon(const char *id, const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_toggle_icons); i++)
        if (holds_word(id, k_toggle_icons[i].word) || holds_word(name, k_toggle_icons[i].word))
            return (int)k_toggle_icons[i].icon;
    return -1;
}

static f32 icon_button_width(App *app) {
    return file_icon_width(app) + px(app, 8);
}

// An on/off control drawn as its icon: in the accent color on a light fill while it is on.
static void icon_button(App *app, RectF box, UiIcon icon, bool on) {
    Renderer *r = app->win->renderer;
    if (on)
        gfx_rect_styled(r, box, color_alpha(g_theme.accent, 0.16f), px(app, UI_RADIUS), 0,
                        g_theme.accent);
    else if (rect_contains(box, app->assist.mouse_x, app->assist.mouse_y))
        gfx_rect_styled(r, box, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                        g_theme.line_highlight);
    ui_icon_draw(app, icon, box, on ? g_theme.accent : g_theme.dim);
}

static f32 flat_width(App *app, const char *label, bool dropdown) {
    return ui_button_width(app, str_from_cstr(label), dropdown ? UI_DROPDOWN : 0);
}

// A control without a frame: its text in a color, a light fill under the mouse.
// One that opens a menu ends with a V.
static void flat_button(App *app, RectF box, const char *label, Color color, bool dropdown) {
    ui_button_ink(app, box, str_from_cstr(label), color, dropdown ? UI_DROPDOWN : 0);
}

// The height of the text in the field, above its row of controls.
// What goes behind a row laid out from Markdown: the band of a code block,
// the box of code in a line. Drawn before the selection, which lies over it.
static void rich_back(App *app, const Row *row, Str line, f32 x, f32 ry, f32 right) {
    Renderer *r = app->win->renderer;
    f32 lh = app->agent->row_h;
    // The current line's color is too close to the panel's in some themes.
    Color code_back = color_alpha(g_theme.text, 0.07f);
    if (row->md_kind == MDC_CODE) {
        f32 bx = x + text_width(app->win->fonts, str_sub(line, 0, MIN(row->pad, line.len)));
        Color band = row->diff > 0   ? color_alpha(g_theme.good, 0.12f)
                     : row->diff < 0 ? color_alpha(g_theme.bad, 0.12f)
                                     : code_back;
        gfx_rect(r, (RectF){bx - px(app, 4), ry, right - bx + px(app, 4), lh}, band);
        return;
    }
    for (u32 k = 0; k < row->run_count; k++) {
        const MdCellRun *run = &row->runs[k];
        if (!(run->flags & MD_CODE) || run->to > line.len || run->from >= run->to) continue;
        f32 x0 = x + text_width(app->win->fonts, str_sub(line, 0, run->from));
        f32 x1 = x + text_width(app->win->fonts, str_sub(line, 0, run->to));
        gfx_rect_styled(
            r, (RectF){x0 - px(app, 2), ry + px(app, 1), x1 - x0 + px(app, 4), lh - px(app, 2)},
            code_back, px(app, UI_RADIUS_MARK), 0, code_back);
    }
}

// The text of a row laid out from Markdown, in its styles: code in the colors
// of its language, a diff's lines in those of what they do, links underlined.
static void rich_text(App *app, const Row *row, Str line, f32 x, f32 ry, f32 clip_left, f32 right,
                      Color color, u32 style) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 base = ry + m.baseline, hair = ui_hair(app);
    if (row->md_kind == MDC_CODE) {
        usize pad = MIN(row->pad, line.len);
        for (usize at = pad; at < line.len;) {
            u8 st = row->styles ? row->styles[at - pad] : 0;
            usize end = at + 1;
            while (end < line.len && (row->styles ? row->styles[end - pad] : 0) == st) end++;
            Color c = row->diff > 0   ? g_theme.good
                      : row->diff < 0 ? g_theme.bad
                      : st            ? theme_syntax(st)
                                      : g_theme.text;
            f32 xs = x + text_width(app->win->fonts, str_sub(line, 0, at));
            draw_text_styled(r, app->win->fonts, str_sub(line, at, end), xs, base, c, clip_left,
                             right, st && !row->diff ? theme_font_style(st) : 0);
            at = end;
        }
        return;
    }
    usize at = 0;
    for (u32 k = 0; at < line.len;) {
        const MdCellRun *run = k < row->run_count ? &row->runs[k] : NULL;
        usize end = line.len;
        u8 flags = 0;
        if (run && run->from <= at) {
            end = MIN(MAX((usize)run->to, at), line.len);
            flags = run->flags;
            k++;
            if (end == at) continue;
        } else if (run) {
            end = MIN((usize)run->from, line.len);
        }
        Str part = str_sub(line, at, end);
        f32 xs = x + text_width(app->win->fonts, str_sub(line, 0, at));
        Color c = flags & MDC_LINK ? g_theme.accent : flags & MDC_DIM ? g_theme.dim : color;
        u32 fs = style | (flags & MD_BOLD ? FONT_BOLD : 0) | (flags & MD_ITALIC ? FONT_ITALIC : 0);
        f32 after = draw_text_styled(r, app->win->fonts, part, xs, base, c, clip_left, right, fs);
        if (flags & MDC_LINK) gfx_rect(r, (RectF){xs, base + px(app, 2), after - xs, hair}, c);
        if (flags & MD_STRIKE)
            gfx_rect(r, (RectF){xs, base - roundf(m.baseline * 0.3f), after - xs, hair}, c);
        at = end;
    }
}

// One row of a picture: the part of it that falls on the row.
static void rich_image(App *app, const Row *row, f32 x, f32 ry) {
    Agent *a = app->agent;
    const Image *im = image_get(app, row->image);
    if (!im || im->state != IMAGE_READY) return;
    RectF band = {a->list.x, MAX(ry, a->list.y), a->list.w, 0};
    band.h = MIN(ry + a->row_h, a->list.y + a->list.h) - band.y;
    if (band.h <= 0) return;
    gfx_clip(app->win->renderer, &band);
    RectF whole = {x, ry - (f32)row->image_row * a->row_h, row->image_w, row->image_h};
    gfx_image(app->win->renderer, im->texture, whole);
    // Each of its rows draws a part of it: one entry for the picture.
    u32 k = a->pictures_shown;
    if (k && a->pictures[k - 1].path == row->image && a->pictures[k - 1].rect.y == whole.y) return;
    if (k < PICTURES_SHOWN) {
        a->pictures[k].rect = whole;
        a->pictures[k].path = row->image;
        a->pictures_shown++;
    }
}

// One row of the card of an attached file: the part of it that falls on the row. The card
// is a tile with the file's icon, then its name and, under it, its type and size or its lines.
static void rich_card(App *app, const Row *row, f32 x, f32 ry, f32 right) {
    Agent *a = app->agent;
    Renderer *r = app->win->renderer;
    const FileCard *card = row->card;
    RectF band = {a->list.x, MAX(ry, a->list.y), a->list.w, 0};
    band.h = MIN(ry + a->row_h, a->list.y + a->list.h) - band.y;
    if (band.h <= 0) return;
    f32 top = ry - (f32)row->card_row * a->row_h, gap = px(app, 4);
    RectF whole = {x, top + gap, MIN(px(app, 260), right - x - px(app, 12)),
                   CARD_ROWS * a->row_h - 2 * gap};
    if (whole.w < whole.h * 2) return;
    gfx_clip(r, &band);
    bool hot = rect_contains(whole, app->assist.mouse_x, app->assist.mouse_y);
    ui_card(app, whole, color_alpha(g_theme.text, hot ? 0.07f : 0.04f),
            hot ? color_alpha(g_theme.accent, 0.6f) : g_theme.panel_border);
    f32 inset = px(app, 6), tile_size = whole.h - 2 * inset;
    RectF tile = {whole.x + inset, whole.y + inset, tile_size, tile_size};
    gfx_rect_styled(r, tile, color_alpha(g_theme.text, 0.06f), px(app, UI_RADIUS), 0, (Color){0});
    f32 icon = roundf(tile_size * 0.6f);
    file_icon_draw_px(app, card->name, tile.x + roundf((tile.w - icon) * 0.5f),
                      tile.y + roundf((tile.h - icon) * 0.5f), icon, g_theme.text);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 tx = tile.x + tile.w + px(app, 10), tr = whole.x + whole.w - px(app, 10);
    f32 lines_h = 2 * um.line_height + px(app, 2);
    f32 ty = whole.y + roundf((whole.h - lines_h) * 0.5f);
    ArenaMark scratch = scratch_begin(NULL);
    Str name = text_fit(scratch.arena, app->win->ui_fonts, card->name, tr - tx);
    Str detail = text_fit(scratch.arena, app->win->ui_fonts, card->detail, tr - tx);
    draw_text(r, app->win->ui_fonts, name, tx, ty + um.baseline, g_theme.text, tx, tr);
    draw_text(r, app->win->ui_fonts, detail, tx, ty + um.line_height + px(app, 2) + um.baseline,
              g_theme.dim, tx, tr);
    scratch_end(scratch);
    // Each of its rows draws a part of it: one entry for the card.
    u32 k = a->cards_shown;
    if (k && a->cards[k - 1].card == card) return;
    if (k < CARDS_SHOWN) {
        a->cards[k].rect = whole;
        a->cards[k].card = card;
        a->cards_shown++;
    }
}

// The card of an attached file under a point, or -1.
static int card_at(const Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y)) return -1;
    for (u32 i = 0; i < a->cards_shown; i++)
        if (rect_contains(a->cards[i].rect, x, y)) return (int)i;
    return -1;
}

static void recording_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    const char *name = strrchr(a->recording, '/') ? strrchr(a->recording, '/') + 1 : a->recording;
    if (item->ref == 0) {
        window_open_file(app->win->window, a->recording);
    } else if (item->ref == 1) {
        window_reveal(app->win->window, a->recording);
    } else if (item->ref == 2) {
        if (platform_trash(a->recording))
            app_set_status(app, "%s was moved to the Trash", name);
        else
            app_set_status(app, "%s could not be moved to the Trash", name);
        a->rows_of = NULL; // its card goes with it
        app->dirty = true;
    }
}

// Opens the file of a card, its lines selected when it is of lines. A video is the system's
// player's to show: the person chooses between that, its folder and the Trash.
static void open_card(App *app, int which) {
    Agent *a = app->agent;
    if (which < 0 || (u32)which >= a->cards_shown) return;
    // The card is the rows', which opening a tab may lay out again.
    const FileCard *card = a->cards[which].card;
    if (str_ends_with(card->name, S(".mp4"))) {
        static const char *const choices[] = {"Open in the System's Player",
                                              "Reveal in File Manager", "Move to Trash", "Cancel"};
        char title[300];
        snprintf(title, sizeof title, "The recording %.*s", (int)MIN(card->name.len, 200),
                 card->name.ptr);
        snprintf(a->recording, sizeof a->recording, "%s", card->path);
        app_ask(app, title, choices, 4, recording_answer);
        return;
    }
    char *path = strdup(card->path);
    ASSERT(path);
    u32 first = card->first, last = card->last;
    Tab *t = app_open_path(app, path);
    if (!t) {
        app_set_status(app, "cannot open %s", path);
    } else {
        app->win->focus = FOCUS_EDITOR;
        if (first && t->kind == TAB_TEXT) {
            // The lines as they are numbered now: the file may have changed since.
            const Rope *text = buf_text(editor_buffer(t->ed));
            u32 rows = rope_offset_to_point(text, rope_len(text)).row + 1;
            first = MIN(first, rows);
            last = CLAMP(last, first, rows);
            editor_select(t->ed, rope_line_end(text, last - 1), rope_line_start(text, first - 1));
        }
        app->dirty = true;
    }
    free(path);
}

// The picture of the conversation under a point, or -1.
static int picture_at(const Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y)) return -1;
    for (u32 i = 0; i < a->pictures_shown; i++)
        if (rect_contains(a->pictures[i].rect, x, y)) return (int)i;
    return -1;
}

// Opens a picture of the conversation in a tab, where it can be zoomed: the one the context
// menu was opened on, or the `which`-th on screen, else the last one of the conversation.
static void open_picture(App *app, int which) {
    Agent *a = app->agent;
    const char *path = NULL;
    if (which > 0 && (u32)which <= a->pictures_shown) path = a->pictures[which - 1].path;
    if (!path && a->menu_picture[0]) path = a->menu_picture;
    for (usize i = a->rows.len; !path && i-- > 0;)
        if (a->rows.items[i].image) path = a->rows.items[i].image;
    if (!path) {
        app_set_status(app, "the conversation shows no picture");
        return;
    }
    // The path is the rows', which opening a tab may lay out again.
    char *copy = strdup(path);
    ASSERT(copy);
    a->menu_picture[0] = 0;
    if (!app_open_path(app, copy)) app_set_status(app, "cannot open %s", copy);
    free(copy);
}

static f32 field_height(App *app, RectF area) {
    return roundf(MIN(px(app, 58), area.h * 0.25f));
}

static f32 a_box_left(RectF area, f32 pad, App *app) {
    return area.x + pad + px(app, 4);
}

void agent_panel_draw(App *app, RectF area) {
    Agent *a = app->agent;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 pad = px(app, UI_PANEL_PAD), lh = m.line_height, bh = lh + px(app, 8), gap = px(app, 6);
    bool is_busy = busy(a);
    // The small box that names what is under the pointer, drawn last, over everything: over a
    // control under the message box, or under a thread's tab.
    char tip[1400] = "";
    RectF tip_at = {0};
    bool tip_below = false;

    // The threads as tabs, as the dock's terminals: the one shown lit, a ring
    // that turns on those at work, a still ? on those waiting for an answer.
    // + at the right for another, Stop beside it while this one works.
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 head_h = bh + px(app, 4), small_h = lh + px(app, 6), hair = ui_hair(app);
    gfx_rect(r, (RectF){area.x, area.y, area.w, head_h}, g_theme.tab_inactive);
    f32 plus = px(app, 30);
    a->top_button = (RectF){area.x + area.w - plus, area.y, plus, head_h};
    {
        bool hover = rect_contains(a->top_button, app->assist.mouse_x, app->assist.mouse_y);
        if (hover)
            gfx_rect_styled(r,
                            (RectF){a->top_button.x + px(app, 3), area.y + px(app, 4),
                                    plus - px(app, 6), head_h - px(app, 8)},
                            g_theme.line_highlight, px(app, UI_RADIUS), 0, g_theme.line_highlight);
        f32 len = px(app, 10), thick = MAX(1, roundf(px(app, 1.5f)));
        f32 cx = roundf(a->top_button.x + plus * 0.5f), cy = roundf(area.y + head_h * 0.5f);
        Color c = hover ? g_theme.text : g_theme.dim;
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
    }
    f32 right_edge = a->top_button.x;
    RectF room = {area.x, area.y, right_edge - area.x, head_h};
    a->strip = room;
    gfx_clip(r, &room);
    f32 tx = area.x, close_w = px(app, 18), tpad = px(app, 10);
    f32 base = area.y + roundf((head_h - um.line_height) * 0.5f) + um.baseline;
    // As wide as its title, but all of them fit: they narrow as there are more,
    // down to a least width. Past that the strip starts late enough for the
    // thread shown to be in it.
    f32 fair = MAX(floorf(room.w / (f32)a->slots.len), px(app, 64));
    a->first_tab = 0;
    f32 used = 0;
    for (u32 k = a->current + 1; k-- > 0;) {
        used += tab_width(app, k, fair, tpad, close_w);
        if (used > room.w && k < a->current) break;
        a->first_tab = k;
    }
    array_clear(&a->slot_tabs);
    for (u32 k = a->first_tab; k < a->slots.len; k++) {
        char label[120];
        tab_label(a, k, label, sizeof label);
        Slot s = slot_at(a, k);
        f32 w = tab_width(app, k, fair, tpad, close_w);
        RectF b = {tx, area.y, w, head_h};
        array_push(&a->slot_tabs, b);
        // Its title in full and where it works, under the pointer.
        if (ui_hot(app, b) && !a->tab_moving) {
            char title[96];
            slot_title(&s, title, sizeof title);
            int n = snprintf(tip, sizeof tip, "%s \xc2\xb7 ", title);
            if (n > 0 && (usize)n < sizeof tip)
                where_text(app, &s.meta, tip + n, sizeof tip - (usize)n);
            tip_at = b;
            tip_below = true;
        }
        bool now = k == a->current;
        if (now) {
            gfx_rect(r, b, g_theme.tab_active);
            if (app->win->focus == FOCUS_AGENT)
                gfx_rect(r, (RectF){b.x, b.y, b.w, MAX(2, px(app, 2))}, g_theme.accent);
        }
        AgentActivity doing = slot_activity(&s);
        Color c = doing == AGENT_ASKING ? g_theme.warn : now ? g_theme.text : g_theme.dim;
        f32 text_r = b.x + b.w - close_w - px(app, 4);
        gfx_clip(r, &(RectF){b.x, b.y, MIN(text_r, room.x + room.w) - b.x, b.h});
        f32 mark_w = tab_mark_width(app, a, k), mark_cx = b.x + tpad + px(app, 6),
            mark_cy = area.y + head_h * 0.5f;
        if (doing == AGENT_ASKING)
            draw_asking(app, mark_cx, mark_cy, px(app, 13),
                        now ? g_theme.tab_active : g_theme.tab_inactive);
        else if (doing == AGENT_WORKING)
            draw_spinner(app, mark_cx, mark_cy, px(app, 5), g_theme.accent);
        else if (slot_state(&s) == THREAD_DONE || slot_state(&s) == THREAD_FAILED)
            draw_unseen(app, mark_cx, mark_cy, px(app, 7),
                        slot_state(&s) == THREAD_FAILED ? g_theme.bad : g_theme.accent);
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), b.x + tpad + mark_w, base, c, b.x,
                  text_r);
        gfx_clip(r, &room);
        // The cross that closes it.
        f32 cx = roundf(b.x + b.w - close_w * 0.5f - px(app, 4)),
            cy = roundf(area.y + head_h * 0.5f);
        // A square behind it under the pointer, as on an editor's tab.
        f32 side = MIN(close_w, head_h - px(app, 8));
        RectF shut = {roundf(cx - side * 0.5f), roundf(cy - side * 0.5f), side, side};
        bool over_shut = ui_hot(app, shut);
        if (over_shut)
            gfx_rect_styled(r, shut, color_alpha(g_theme.dim, 0.2f), px(app, UI_RADIUS), 0,
                            g_theme.dim);
        draw_cross(r, cx, cy, px(app, 3.5f), hair, over_shut ? g_theme.text : g_theme.dim);
        gfx_rect(r, (RectF){b.x + b.w - hair, b.y, hair, b.h}, g_theme.gutter_line);
        tx += w;
        if (tx > room.x + room.w) break;
    }
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){area.x, area.y + head_h - hair, area.w, hair}, g_theme.gutter_line);
    // Where the tab dragged would go, when that is another place.
    u32 drop_before;
    if (tab_drop_before(a, a->tab_x, a->tab_y, &drop_before) && drop_before != a->current &&
        drop_before != a->current + 1) {
        u32 i = drop_before - a->first_tab;
        f32 at = i < a->slot_tabs.len ? a->slot_tabs.items[i].x
                                      : a->slot_tabs.items[i - 1].x + a->slot_tabs.items[i - 1].w;
        gfx_rect(r, (RectF){at - px(app, 1), area.y, MAX(2, px(app, 2)), head_h}, g_theme.accent);
    }
    const char *busy_installing = installing(a);

    // Bottom: one frame with the field and, under the text, a row of
    // controls without frames: the agent's other choices at the left, its mode
    // and the model at the right. They go onto more rows when they do not fit.
    u32 option_count = 0;
    const AcpOption *opts = a->chosen >= 0 && a->acp ? acp_options(a->acp, &option_count) : NULL;
    const AcpModels *models = a->chosen >= 0 && a->acp ? acp_models(a->acp) : NULL;
    option_count = MIN(option_count, ACP_MAX_OPTIONS);
    a->option_shown = 0;
    a->model_button = (RectF){0};
    char labels[ACP_MAX_OPTIONS + 8][200];
    f32 widths[ACP_MAX_OPTIONS + 8], xs[ACP_MAX_OPTIONS + 8];
    u32 rowof[ACP_MAX_OPTIONS + 8];
    bool right[ACP_MAX_OPTIONS + 8];
    int icons[ACP_MAX_OPTIONS + 8]; // a UiIcon for an on/off control that has one, else -1
    u32 count = 0;
    for (; count < option_count; count++) {
        const AcpOption *o = &opts[count];
        const char *now = o->choices.current >= 0 ? o->choices.items[o->choices.current].name : "?";
        right[count] = !strcmp(o->category, "mode");
        icons[count] = toggle_on(o) >= 0 ? toggle_icon(o->id, o->name) : -1;
        // A toggle shows its name alone, lit when it is on.
        if (right[count])
            snprintf(labels[count], sizeof labels[count], "%s", now);
        else if (toggle_on(o) >= 0)
            snprintf(labels[count], sizeof labels[count], "%s", o->name);
        else
            snprintf(labels[count], sizeof labels[count], "%s: %s", o->name, now);
    }
    // The model: the agent's, or Wye's own.
    const char *model = NULL;
    if (models && models->current >= 0 && (u32)models->current < models->count)
        model = models->items[models->current].name;
    else if (a->chosen < 0)
        model = a->config.model[0] ? a->config.model : "Select a model";
    u32 model_index = count;
    if (model) {
        snprintf(labels[count], sizeof labels[count], "%s", model);
        right[count++] = true;
    }
    // Where the thread works: the branch, lit in a worktree, and the folder in its tip.
    char where_branch[160];
    const char *where_folder;
    WhereKind where = thread_where(app, &a->meta, where_branch, sizeof where_branch, &where_folder);
    u32 where_index = UINT32_MAX;
    a->where_button = (RectF){0};
    a->where_label[0] = 0;
    if (where_branch[0] || where != WHERE_PROJECT) {
        where_index = count;
        snprintf(labels[count], sizeof labels[count], "%s",
                 where_branch[0] ? where_branch : "worktree");
        snprintf(a->where_label, sizeof a->where_label, "%s", labels[count]);
        right[count++] = true;
    }
    // Wye's own permission mode for the thread: what its agent may run.
    u32 mode_index = count;
    snprintf(labels[count], sizeof labels[count], "%s", mode_label(app, &a->meta));
    right[count++] = true;
    a->mode_button = (RectF){0};
    // A file to send with the message, with @.
    u32 attach_index = count;
    snprintf(labels[count], sizeof labels[count], "@");
    right[count++] = false;
    a->attach_button = (RectF){0};
    // Follow: the editors go where the agent works. Lit while they do.
    u32 follow_index = count;
    snprintf(labels[count], sizeof labels[count], "Follow");
    icons[count] = toggle_icon("follow", "Follow");
    right[count++] = false;
    a->follow_button = (RectF){0};
    // What is talked to: Claude Agent, another agent, or Wye's own models.
    u32 chooser_index = count;
    snprintf(labels[count], sizeof labels[count], "%s%s%s",
             a->chosen < 0 ? "Wye Agent" : agent_name(a), busy_installing ? " \xc2\xb7 " : "",
             busy_installing ? busy_installing : "");
    right[count++] = false;
    a->chooser = (RectF){0};
    // A thread about a review asks for a review, or for the change explained, in one click.
    u32 review_index = UINT32_MAX, explain_index = UINT32_MAX;
    a->ask_review = a->ask_explain = (RectF){0};
    if (a->meta.review[0]) {
        review_index = count;
        snprintf(labels[count], sizeof labels[count], "Review");
        right[count++] = false;
        explain_index = count;
        snprintf(labels[count], sizeof labels[count], "Explain");
        right[count++] = false;
    }
    f32 inner_l = a_box_left(area, pad, app);
    f32 avail = MAX(area.w - 2 * pad - px(app, 8), px(app, 20)), sep = px(app, 2);
    // The left ones first, then the right ones; each row as full as it can be, and
    // the right ones pushed to the end of their row.
    u32 order[ACP_MAX_OPTIONS + 8], n = 0, rows = 1;
    order[n++] = attach_index;
    order[n++] = chooser_index;
    if (review_index != UINT32_MAX) order[n++] = review_index;
    if (explain_index != UINT32_MAX) order[n++] = explain_index;
    for (u32 i = 0; i < count; i++)
        if (!right[i] && i != attach_index && i != chooser_index && i != review_index &&
            i != explain_index)
            order[n++] = i;
    for (u32 i = 0; i < count; i++)
        if (right[i]) order[n++] = i;
    f32 lx = 0;
    for (u32 k = 0; k < count; k++) {
        u32 i = order[k];
        bool menu = (right[i] && i != where_index) || i == chooser_index;
        bool icon = i < option_count || i == follow_index ? icons[i] >= 0 : false;
        widths[i] = icon ? icon_button_width(app) : MIN(flat_width(app, labels[i], menu), avail);
        if (lx > 0 && lx + widths[i] > avail) {
            rows++;
            lx = 0;
        }
        xs[i] = lx;
        rowof[i] = rows - 1;
        lx += widths[i] + sep;
    }
    for (u32 row = 0; row < rows; row++) {
        f32 end = 0, shift;
        for (u32 i = 0; i < count; i++)
            if (rowof[i] == row) end = MAX(end, xs[i] + widths[i]);
        shift = avail - end;
        for (u32 i = 0; i < count; i++)
            if (rowof[i] == row && right[i]) xs[i] += shift;
    }
    f32 bar_h = count ? rows * small_h : 0;
    f32 text_h = field_height(app, area);
    // What goes with the message, as chips over the text: the file's name and a
    // cross that takes it out. They go onto more rows when they do not fit.
    f32 chip_h = small_h, chip_gap = px(app, 4), cross = px(app, 16);
    f32 chips_h = 0, cx0 = 0;
    u32 chip_rows = 0;
    for (usize i = 0; i < a->attached.len; i++) {
        Attachment *at = &a->attached.items[i];
        const char *slash = strrchr(at->name, '/');
        f32 icon_w = app->settings.file_icons ? file_icon_width(app) : 0;
        f32 w = MIN(
            px(app, 8) + icon_w +
                ceilf(text_width(app->win->ui_fonts, str_from_cstr(slash ? slash + 1 : at->name))) +
                px(app, 4) + cross,
            avail);
        if (!chip_rows || (cx0 > 0 && cx0 + w > avail)) {
            chip_rows++;
            cx0 = 0;
        }
        at->chip = (RectF){cx0, (f32)(chip_rows - 1) * (chip_h + chip_gap), w, chip_h};
        cx0 += w + chip_gap;
    }
    if (chip_rows) chips_h = chip_rows * (chip_h + chip_gap) + px(app, 2);
    f32 box_h = chips_h + text_h + bar_h + px(app, 6);
    a->box = (RectF){area.x + pad, area.y + area.h - pad - box_h, area.w - 2 * pad, box_h};
    gfx_rect_styled(r, a->box, g_theme.background, px(app, UI_RADIUS_CARD), ui_hair(app),
                    app->win->focus == FOCUS_AGENT || a->drop_lit ? g_theme.accent
                                                                  : g_theme.panel_border);
    gfx_clip(r, &a->box);
    for (usize i = 0; i < a->attached.len; i++) {
        Attachment *at = &a->attached.items[i];
        at->chip.x += inner_l;
        at->chip.y += a->box.y + px(app, 6);
        RectF c = at->chip;
        at->close = (RectF){c.x + c.w - cross, c.y, cross, c.h};
        gfx_rect_styled(r, c, color_alpha(g_theme.accent, 0.14f), px(app, UI_RADIUS), ui_hair(app),
                        color_alpha(g_theme.accent, 0.5f));
        const char *slash = strrchr(at->name, '/');
        // The file's icon, as in the tree: an image looks like one.
        f32 icon_w = app->settings.file_icons
                         ? file_icon_draw(app, str_from_cstr(at->name), false, false,
                                          c.x + px(app, 6), c.y, c.h, g_theme.text)
                         : 0;
        draw_text(r, app->win->ui_fonts, str_from_cstr(slash ? slash + 1 : at->name),
                  c.x + px(app, 8) + icon_w,
                  c.y + roundf((c.h - um.line_height) * 0.5f) + um.baseline, g_theme.text, c.x,
                  at->close.x);
        bool hot = rect_contains(at->close, app->assist.mouse_x, app->assist.mouse_y);
        f32 mx = roundf(at->close.x + cross * 0.5f - px(app, 2)), my = roundf(c.y + c.h * 0.5f);
        f32 d = px(app, 3);
        for (int k = -3; k <= 3; k++) {
            f32 o = d * (f32)k / 3.0f;
            Color col = hot ? g_theme.text : g_theme.dim;
            gfx_rect(r, (RectF){roundf(mx + o), roundf(my + o), hair, hair}, col);
            gfx_rect(r, (RectF){roundf(mx + o), roundf(my - o), hair, hair}, col);
        }
    }
    gfx_clip(r, NULL);
    f32 bar_y = a->box.y + chips_h + text_h + px(app, 2);
    gfx_clip(r, &a->box);
    for (u32 i = 0; i < count; i++) {
        RectF b = {inner_l + xs[i], bar_y + rowof[i] * small_h, widths[i], small_h};
        if (model && i == model_index) {
            a->model_button = b;
            flat_button(app, b, labels[i], g_theme.text, true);
        } else if (i == where_index) {
            a->where_button = b;
            flat_button(app, b, labels[i], where == WHERE_PROJECT ? g_theme.dim : g_theme.accent,
                        false);
            if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                tip_at = b;
                where_text(app, &a->meta, tip, sizeof tip);
            }
        } else if (i == mode_index) {
            a->mode_button = b;
            flat_button(app, b, labels[i],
                        thread_mode(app, &a->meta) == TOOL_MODE_PLAN ? g_theme.accent : g_theme.dim,
                        true);
        } else if (i == attach_index) {
            a->attach_button = b;
            flat_button(app, b, labels[i], g_theme.dim, false);
        } else if (i == follow_index) {
            a->follow_button = b;
            icon_button(app, b, (UiIcon)icons[i], a->following);
            if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                tip_at = b;
                snprintf(tip, sizeof tip, "Follow the agent: %s", a->following ? "on" : "off");
            }
        } else if (i == chooser_index) {
            a->chooser = b;
            flat_button(app, b, labels[i], g_theme.text, true);
        } else if (i == review_index || i == explain_index) {
            *(i == review_index ? &a->ask_review : &a->ask_explain) = b;
            flat_button(app, b, labels[i], g_theme.accent, false);
        } else {
            a->option_buttons[i] = b;
            bool lit = toggle_on(&opts[i]) >= 0 && opts[i].choices.current == toggle_on(&opts[i]);
            if (icons[i] >= 0) {
                icon_button(app, b, (UiIcon)icons[i], lit);
                if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                    tip_at = b;
                    snprintf(tip, sizeof tip, "%s: %s", opts[i].name, lit ? "on" : "off");
                }
            } else {
                flat_button(app, b, labels[i], lit ? g_theme.accent : g_theme.dim, right[i]);
            }
        }
    }
    gfx_clip(r, NULL);
    a->option_shown = option_count;
    app_hint(app, a->model_button, "agent-choose-model");
    app_hint(app, a->mode_button, "agent-permission-mode");
    app_hint(app, a->where_button, "agent-open-worktree");
    app_hint(app, a->attach_button, "agent-add-file");
    app_hint(app, a->follow_button, "agent-follow");
    app_hint(app, a->ask_review, "review-agent-review");
    app_hint(app, a->ask_explain, "review-agent-explain");
    app_hint(app, a->stop_button, "agent-stop");
    app_hint(app, a->send_button, "agent-send");

    // Over the frame: the tokens, what goes with the message, the changes to review.
    f32 y = a->box.y - gap;
    char usage[200];
    usage_text(a, usage, sizeof usage);
    if (usage[0]) {
        y -= lh;
        f32 w = text_width(app->win->ui_fonts, str_from_cstr(usage));
        draw_text(r, app->win->ui_fonts, str_from_cstr(usage),
                  MAX(area.x + area.w - pad - w, area.x + pad),
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    // Over it, the project's rules file that Wye Agent follows, the person's own default rules,
    // and the profile when it is not the one that offers every tool.
    const char *rules =
        a->chosen < 0 ? rules_shown(app, a->meta.root[0] ? a->meta.root : app->root) : "";
    u32 own = a->chosen < 0 ? agent_default_rule_count(app) : 0;
    const char *profile = a->chosen < 0 ? agent_profile_label(app) : "";
    if (rules[0] || own || profile[0]) {
        y -= lh;
        char label[200], mine[48] = "", part[96] = "";
        if (own) snprintf(mine, sizeof mine, "%s%u of yours", rules[0] ? " + " : "", own);
        if (rules[0] || own) snprintf(part, sizeof part, "Rules: %s%s", rules, mine);
        snprintf(label, sizeof label, "%s%s%s", part, part[0] && profile[0] ? " \xc2\xb7 " : "",
                 profile);
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    // A message being edited says so over the field, as the queue does.
    {
        u32 note;
        if (editing_note(a, &note)) {
            y -= lh;
            draw_text(r, app->win->ui_fonts,
                      S("Editing \xc2\xb7 Enter resends \xc2\xb7 Esc cancels"), area.x + pad,
                      ui_text_base(app->win->ui_fonts, y, lh), g_theme.accent, area.x,
                      area.x + area.w - pad);
            y -= gap;
        }
    }
    // The messages waiting for the turn to end, the first to go at the top.
    a->queue_shown = 0;
    const MessageQueue *queue = waiting(a);
    if (queue && queue->items.len) {
        u32 total = (u32)queue->items.len, shown = MIN(total, QUEUE_SHOWN);
        f32 side = small_h, left = area.x + pad, width = area.w - 2 * pad;
        y -= shown * small_h;
        for (u32 i = 0; i < shown; i++) {
            const Queued *q = &queue->items.items[i];
            RectF row = {left, y + (f32)i * small_h, width, small_h};
            a->queue_rows[i] = row;
            a->queue_close[i] = (RectF){row.x + row.w - side, row.y, side, side};
            a->queue_now[i] = (RectF){row.x + row.w - 2 * side, row.y, side, side};
            bool over = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y);
            gfx_rect_styled(r, row, over ? g_theme.line_highlight : g_theme.background,
                            px(app, UI_RADIUS), 0, g_theme.background);
            // Its first line; what does not fit is cut by the buttons.
            Str text = q->shown.len ? q->shown : S("(images)");
            usize len = 0;
            while (len < text.len && text.ptr[len] != '\n') len++;
            char label[16];
            snprintf(label, sizeof label, "%u", i + 1);
            f32 ty = row.y + roundf((small_h - um.line_height) * 0.5f) + um.baseline;
            draw_text(r, app->win->ui_fonts, str_from_cstr(label), row.x + px(app, 6), ty,
                      g_theme.dim, row.x, row.x + px(app, 24));
            draw_text(r, app->win->ui_fonts, str_sub(text, 0, len), row.x + px(app, 24), ty,
                      g_theme.text, row.x, a->queue_now[i].x - px(app, 4));
            // An arrow pointing up sends it now, a cross takes it out.
            bool hot_now = rect_contains(a->queue_now[i], app->assist.mouse_x, app->assist.mouse_y);
            bool hot_close =
                rect_contains(a->queue_close[i], app->assist.mouse_x, app->assist.mouse_y);
            f32 d = px(app, 3), my = roundf(row.y + small_h * 0.5f);
            f32 ax = roundf(a->queue_now[i].x + side * 0.5f);
            f32 mx = roundf(a->queue_close[i].x + side * 0.5f);
            Color now_color = hot_now ? g_theme.accent : g_theme.dim;
            Color close_color = hot_close ? g_theme.text : g_theme.dim;
            gfx_rect(r, (RectF){ax, my - d, hair, 2 * d + hair}, now_color);
            for (int k = -3; k <= 3; k++) {
                f32 o = d * (f32)k / 3.0f;
                gfx_rect(r, (RectF){roundf(ax + o), roundf(my - d + fabsf(o)), hair, hair},
                         now_color);
                gfx_rect(r, (RectF){roundf(mx + o), roundf(my + o), hair, hair}, close_color);
                gfx_rect(r, (RectF){roundf(mx + o), roundf(my - o), hair, hair}, close_color);
            }
        }
        a->queue_shown = shown;
        y -= lh;
        // Short: the panel is often narrow. Held is the state that needs saying.
        char label[160];
        char more[40] = "";
        if (total > shown) snprintf(more, sizeof more, " (%u shown)", shown);
        snprintf(label, sizeof label, "Queued: %u%s%s", total, more,
                 queue->held ? " \xc2\xb7 held, Enter sends" : "");
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), queue->held ? g_theme.warn : g_theme.dim,
                  area.x, area.x + area.w - pad);
        y -= gap;
    }
    a->review = a->accept_all = a->reject_all = (RectF){0};
    if (a->changes.len) {
        f32 w = roundf((area.w - 2 * pad - gap) / 2);
        y -= bh;
        a->accept_all = (RectF){area.x + pad, y, w, bh};
        a->reject_all = (RectF){area.x + pad + w + gap, y, w, bh};
        y -= bh + gap;
        a->review = (RectF){area.x + pad, y, area.w - 2 * pad, bh};
        button(app, a->review, "Review Changes", true);
        button(app, a->accept_all, "Accept All", false);
        button(app, a->reject_all, "Reject All", false);
        y -= lh + px(app, 2);
        u32 deleted = 0, renamed = 0;
        for (usize i = 0; i < a->changes.len; i++) {
            deleted += a->changes.items[i].deleting;
            renamed += a->changes.items[i].to != NULL;
        }
        // Short: the panel is often narrow.
        char label[120], gone[24] = "", moved[24] = "";
        if (deleted) snprintf(gone, sizeof gone, ", %u deleted", deleted);
        if (renamed) snprintf(moved, sizeof moved, ", %u renamed", renamed);
        if (deleted || renamed)
            snprintf(label, sizeof label, "Proposed: %u file%s%s%s", (u32)a->changes.len,
                     a->changes.len == 1 ? "" : "s", gone, moved);
        else
            snprintf(label, sizeof label, "Proposed changes in %u file%s", (u32)a->changes.len,
                     a->changes.len == 1 ? "" : "s");
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.warn, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    f32 list_top = area.y + head_h + gap;
    a->list = (RectF){area.x, list_top, area.w, MAX(y - list_top, 0)};

    // The conversation.
    u32 cols = (u32)MAX((a->list.w - 2 * pad) / MAX(m.space_width, 1), 8);
    layout_rows(app, cols);
    f64 max = MAX((f64)a->rows.len * lh + px(app, 4) - a->list.h, 0);
    if (a->follow || a->scroll >= max) {
        a->scroll = max;
        a->follow = true;
    }
    a->scroll = CLAMP(a->scroll, 0, max);
    a->rows_x = area.x + pad;
    a->rows_indent = m.space_width * 3;
    a->user_indent = px(app, 4);
    a->row_h = lh;
    u32 edited = 0;
    bool editing = editing_note(a, &edited);
    bool editable = a->chosen < 0 && a->thread;
    if (a->selected && a->sel_of != transcript(a)) a->selected = a->selecting = false;
    TranscriptPoint lo = a->sel_anchor, hi = a->sel_head;
    if (hi.note < lo.note || (hi.note == lo.note && hi.offset < lo.offset)) {
        lo = a->sel_head;
        hi = a->sel_anchor;
    }
    gfx_clip(r, &a->list);
    ArenaMark scratch = scratch_begin(NULL);
    // The person's messages in frames of the editor's color; the
    // agent's answers stay on the panel. A frame lights up under the pointer
    // when its message can be edited, and stays lit while it is.
    a->boxes_shown = 0;
    a->stamps_shown = 0;
    a->code_blocks_shown = 0;
    a->pictures_shown = 0;
    a->cards_shown = 0;
    a->edit_button = (RectF){0};
    a->undo_button = (RectF){0};
    f32 mx = app->assist.mouse_x, my = app->assist.mouse_y;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *row = &a->rows.items[i];
        if (row->kind != NOTE_USER || !row->first || row->blank) continue;
        usize last = i;
        while (last + 1 < a->rows.len && a->rows.items[last + 1].note == row->note) last++;
        f32 vpad = roundf(MIN(px(app, 6), lh * 0.4f));
        f32 top = a->list.y + (f32)i * lh - (f32)floor(a->scroll) - vpad;
        f32 bottom = a->list.y + (f32)(last + 1) * lh - (f32)floor(a->scroll) + vpad;
        i = last;
        if (bottom < a->list.y || top > a->list.y + a->list.h) continue;
        RectF frame = {area.x + pad - px(app, 6), top, area.w - 2 * pad + px(app, 12),
                       bottom - top};
        bool over = rect_contains(a->list, mx, my) && rect_contains(frame, mx, my);
        bool this_edited = editing && row->note == edited;
        Color border = this_edited                    ? g_theme.accent
                       : over && editable && !editing ? color_alpha(g_theme.accent, 0.6f)
                                                      : g_theme.panel_border;
        gfx_rect_styled(r, frame, g_theme.background, px(app, UI_RADIUS_CARD),
                        this_edited ? MAX(2, px(app, 2)) : hair, border);
        // When it was sent, on the blank row above the frame, at its left.
        const Transcript *tr = transcript(a);
        i64 sent = tr && row->note < tr->notes.len ? tr->notes.items[row->note].at : 0;
        if (sent > 0 && a->stamps_shown < STAMPS_SHOWN) {
            u32 k = a->stamps_shown;
            char *label = a->stamp_text[k];
            clock_text(sent, false, label, sizeof a->stamp_text[k]);
            f32 w = text_width(app->win->ui_fonts, str_from_cstr(label));
            RectF at = {frame.x + px(app, 6), frame.y - lh, w, lh};
            if (rect_contains(a->list, mx, my) && rect_contains(at, mx, my)) {
                full_time(sent, label, sizeof a->stamp_text[k]);
                at.w = text_width(app->win->ui_fonts, str_from_cstr(label));
            }
            draw_text(r, app->win->ui_fonts, str_from_cstr(label), at.x,
                      at.y + roundf((lh - um.line_height) * 0.5f) + um.baseline, g_theme.dim,
                      area.x, area.x + area.w);
            a->stamps[a->stamps_shown++] = at;
        }
        if (a->boxes_shown < BOXES_SHOWN) {
            a->boxes[a->boxes_shown] = frame;
            a->box_notes[a->boxes_shown++] = row->note;
        }
        if (over && editable && !this_edited) {
            // Over the top edge at the right: the controls of a message.
            const char *label = "Edit";
            f32 bw = flat_width(app, label, false), bh2 = lh;
            RectF b = {frame.x + frame.w - bw - px(app, 8), MAX(frame.y - bh2 * 0.5f, a->list.y),
                       bw, bh2};
            gfx_rect_styled(r, b, g_theme.background, px(app, UI_RADIUS), hair,
                            g_theme.panel_border);
            flat_button(app, b, label, g_theme.text, false);
            a->edit_button = b;
            a->edit_note = row->note;
        }
    }
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *row = &a->rows.items[i];
        f32 ry = a->list.y + (f32)i * lh - (f32)floor(a->scroll);
        if (row->blank || ry + lh < a->list.y || ry > a->list.y + a->list.h) continue;
        // The Edit button sits on the frame's first row.
        if (a->edit_button.w > 0 && ry < a->edit_button.y + a->edit_button.h &&
            ry + lh > a->edit_button.y && row->note == a->edit_note) {
            RectF left = {a->list.x, a->list.y, a->edit_button.x - a->list.x, a->list.h};
            gfx_clip(r, &left);
        }
        f32 x = area.x + pad;
        Color color = g_theme.text;
        u32 style = 0;
        i32 stamp = -1; // a mark of time: what it says, in a->stamp_text
        switch (row->kind) {
        case NOTE_USER:
            x += a->user_indent;
            break;
        case NOTE_THOUGHT:
            color = g_theme.dim;
            style = FONT_ITALIC;
            break;
        case NOTE_TOOL: {
            if (row->first) {
                UiIcon icon = row->status == NOTE_FAILED ? UI_ERROR
                              : row->status == NOTE_DONE ? UI_CHECK
                                                         : UI_BOLT;
                Color c = row->status == NOTE_FAILED ? g_theme.bad
                          : row->status == NOTE_DONE ? g_theme.good
                                                     : g_theme.warn;
                ui_icon_draw(app, icon, (RectF){x, ry, lh, lh}, c);
            }
            x += m.space_width * 3;
            color = g_theme.dim;
            break;
        }
        case NOTE_ERROR:
            color = g_theme.bad;
            break;
        case NOTE_INFO:
        case ROW_HINT:
            color = g_theme.dim;
            if (row->change) {
                // Between two rules, as a break in the conversation.
                f32 w = 0, air = px(app, 10), cy = roundf(ry + lh * 0.5f);
                f32 from = x, to = area.x + area.w - pad;
                x = change_left(app, row, &w);
                if (x - air > from)
                    gfx_rect(r, (RectF){from, cy, x - air - from, hair}, g_theme.panel_border);
                if (to > x + w + air)
                    gfx_rect(r, (RectF){x + w + air, cy, to - x - w - air, hair},
                             g_theme.panel_border);
                if (change_undoable(a, row)) {
                    f32 bw = flat_width(app, "Undo", false);
                    a->undo_button = (RectF){x + w - bw, ry, bw, lh};
                    flat_button(app, a->undo_button, "Undo", g_theme.accent, false);
                }
            }
            break;
        case ROW_DAY:
        case ROW_TURN: {
            // A day or a pause between two rules, in the middle; the end of a turn at the
            // right. Under the pointer, either says all of the date.
            u32 k = a->stamps_shown;
            if (k >= STAMPS_SHOWN) break;
            char *label = a->stamp_text[k];
            snprintf(label, sizeof a->stamp_text[k], "%.*s", STR_ARG(row->text));
            f32 w = text_width(app->win->fonts, str_from_cstr(label));
            f32 to = area.x + area.w - pad;
            RectF at = row->kind == ROW_DAY ? (RectF){roundf(x + (to - x - w) * 0.5f), ry, w, lh}
                                            : (RectF){to - w, ry, w, lh};
            if (rect_contains(a->list, mx, my) && rect_contains(at, mx, my)) {
                char full[80];
                full_time(row->when, full, sizeof full);
                if (row->kind == ROW_TURN) {
                    char length[32];
                    when_length(row->when - row->since, length, sizeof length);
                    snprintf(label, sizeof a->stamp_text[k], "%s \xc2\xb7 %s", full, length);
                } else {
                    snprintf(label, sizeof a->stamp_text[k], "%s", full);
                }
                f32 wide = text_width(app->win->fonts, str_from_cstr(label));
                at.x = row->kind == ROW_DAY ? roundf(x + (to - x - wide) * 0.5f) : to - wide;
                at.w = wide;
            }
            if (row->kind == ROW_DAY) {
                f32 air = px(app, 10), cy = roundf(ry + lh * 0.5f);
                if (at.x - air > x)
                    gfx_rect(r, (RectF){x, cy, at.x - air - x, hair}, g_theme.panel_border);
                if (to > at.x + at.w + air)
                    gfx_rect(r, (RectF){at.x + at.w + air, cy, to - at.x - at.w - air, hair},
                             g_theme.panel_border);
            }
            stamp = (i32)k;
            a->stamps[a->stamps_shown++] = at;
            x = at.x;
            color = g_theme.dim;
            break;
        }
        case ROW_BUSY: {
            // The same marks as the thread's tab, and what is awaited.
            Slot now = live(a);
            f32 cy = ry + lh * 0.5f;
            if (slot_activity(&now) == AGENT_ASKING) {
                draw_asking(app, x + lh * 0.5f, cy, px(app, 13), g_theme.background);
                color = g_theme.warn;
            } else {
                draw_spinner(app, x + lh * 0.5f, cy, px(app, 5), g_theme.accent);
                color = g_theme.dim;
            }
            x += lh + px(app, 4);
            break;
        }
        default:
            break;
        }
        // While a message is edited, what would go with it is in the background.
        if (editing && row->note != NO_NOTE && row->note > edited) color = g_theme.dim;
        // Tabs have no width of their own here.
        Str shown = row->text;
        if (stamp >= 0) shown = str_from_cstr(a->stamp_text[stamp]);
        if (row->kind == ROW_BUSY) {
            Slot now = live(a);
            shown =
                slot_activity(&now) == AGENT_ASKING ? S("Waiting for your answer") : S("Working");
        }
        char *line = str_cstr(scratch.arena, shown);
        for (char *c = line; *c; c++)
            if (*c == '\t') *c = ' ';
        f32 row_right = area.x + area.w - px(app, 4);
        if (row->image) {
            rich_image(app, row, x, ry);
            gfx_clip(r, &a->list);
            continue;
        }
        if (row->card) {
            rich_card(app, row, x, ry, row_right);
            gfx_clip(r, &a->list);
            continue;
        }
        if (row->rich) rich_back(app, row, (Str){line, shown.len}, x, ry, row_right);
        // The code blocks on screen: rows of one block share its text.
        if (row->rich && row->md_kind == MDC_CODE && row->code.ptr) {
            u32 *shown_blocks = &a->code_blocks_shown, k = *shown_blocks;
            if (k && a->code_blocks[k - 1].code.ptr == row->code.ptr) {
                a->code_blocks[k - 1].rect.h = ry + lh - a->code_blocks[k - 1].rect.y;
            } else if (k < CODE_BLOCKS_SHOWN) {
                f32 bx = x - px(app, 4);
                a->code_blocks[k].rect = (RectF){bx, ry, row_right - bx, lh};
                a->code_blocks[k].code = row->code;
                (*shown_blocks)++;
            }
        }
        if (a->selected && row->note != NO_NOTE && row->note >= lo.note && row->note <= hi.note) {
            u32 start = row->offset, end = row->offset + (u32)row->text.len;
            u32 s0 = row->note == lo.note ? MAX(lo.offset, start) : start;
            u32 s1 = row->note == hi.note ? MIN(hi.offset, end) : end;
            // A selection that goes on past the row takes its line break too: a little more.
            bool more = hi.note > row->note || hi.offset > end;
            if (s0 <= end && s1 >= s0 && (s1 > s0 || more)) {
                f32 xa = x + text_width(app->win->fonts, (Str){line, s0 - start});
                f32 xb = x + text_width(app->win->fonts, (Str){line, s1 - start}) +
                         (more ? m.space_width : 0);
                gfx_rect(r, (RectF){xa, ry, xb - xa, lh}, g_theme.selection);
            }
        }
        if (row->rich)
            rich_text(app, row, (Str){line, shown.len}, x, ry, area.x, row_right, color, style);
        else
            draw_text_styled(r, app->win->fonts, str_from_cstr(line), x, ry + m.baseline, color,
                             area.x, row_right, style);
        gfx_clip(r, &a->list);
    }
    // A note of the agent's under the pointer says when it began, at the right of its first
    // row; a call that ended also how long it took.
    i32 timed = timed_row_at(a, mx, my);
    if (timed >= 0 && a->stamps_shown < STAMPS_SHOWN) {
        const Note *said = &transcript(a)->notes.items[a->rows.items[timed].note];
        u32 sk = a->stamps_shown;
        char *label = a->stamp_text[sk];
        clock_text(said->at, true, label, sizeof a->stamp_text[sk]);
        if (said->kind == NOTE_TOOL && said->status != NOTE_RUNNING && said->until > said->at) {
            char length[32];
            when_length(said->until - said->at, length, sizeof length);
            usize len = strlen(label);
            snprintf(label + len, sizeof a->stamp_text[sk] - len, " \xc2\xb7 %s", length);
        }
        f32 w = text_width(app->win->fonts, str_from_cstr(label)), air = px(app, 8);
        f32 ry = a->list.y + (f32)timed * lh - (f32)floor(a->scroll);
        RectF at = {area.x + area.w - pad - w, ry, w, lh};
        gfx_rect(r, (RectF){at.x - air, ry, w + air + pad, lh}, g_theme.sidebar);
        draw_text(r, app->win->fonts, str_from_cstr(label), at.x, ry + m.baseline, g_theme.dim,
                  area.x, area.x + area.w);
        a->stamps[a->stamps_shown++] = at;
    }
    // The Copy button of the code block under the pointer, at its top right, over its text.
    a->code_copy = (RectF){0};
    a->code_copy_block = -1;
    int under = code_block_at(a, mx, my);
    if (under >= 0 && rect_contains(a->list, mx, my)) {
        RectF block = a->code_blocks[under].rect;
        bool copied = a->code_copied == a->code_blocks[under].code.ptr &&
                      app->now_ns < a->code_copied_ns + COPIED_NS;
        const char *label = copied ? "Copied" : "Copy";
        f32 bw = flat_width(app, label, false), top = MAX(block.y, a->list.y);
        a->code_copy = (RectF){block.x + block.w - bw - px(app, 4), top + px(app, 1), bw, lh};
        a->code_copy_block = under;
        gfx_rect_styled(r, a->code_copy, g_theme.panel, px(app, UI_RADIUS), ui_hair(app),
                        g_theme.panel_border);
        flat_button(app, a->code_copy, label, copied ? g_theme.good : g_theme.text, false);
        app_hint(app, a->code_copy, "agent-copy-code");
    }
    scrollbar_draw(app, a, a->list, a->scroll, max, 0, 0);
    scratch_end(scratch);
    gfx_clip(r, NULL);

    bool typing = app->win->focus == FOCUS_AGENT;
    RectF inner = {a->box.x + px(app, 2), a->box.y + chips_h + px(app, 4), a->box.w - px(app, 4),
                   field_height(app, area) - px(app, 4)};
    // A round button stands in the message box, at the end of its first line: Send, with an
    // arrow, while the agent is idle, and Stop, with a square, while it works. The text makes
    // room for it.
    f32 round_side = roundf(MIN(lh + px(app, 4), inner.h));
    RectF round_button = {inner.x + inner.w - round_side - px(app, 6),
                          inner.y + roundf((lh - round_side) * 0.5f) + px(app, 1), round_side,
                          round_side};
    inner.w -= round_side + px(app, 10);
    a->stop_button = is_busy ? round_button : (RectF){0};
    a->send_button = is_busy ? (RectF){0} : round_button;
    eview_update(&a->input_view, 1, m, inner, app->win->scale, app->now_ns);
    a->input_view.focused = typing;
    eview_draw(&a->input_view, r, app->win->fonts, app->win->scale, app->now_ns);
    if (is_busy) {
        RectF b = a->stop_button;
        bool hot = rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect_styled(r, b, color_alpha(g_theme.bad, hot ? 0.38f : 0.2f), b.w * 0.5f,
                        ui_hair(app), color_alpha(g_theme.bad, hot ? 1.0f : 0.7f));
        f32 sq = roundf(b.w * 0.36f);
        RectF square = {roundf(b.x + (b.w - sq) * 0.5f), roundf(b.y + (b.h - sq) * 0.5f), sq, sq};
        gfx_rect_styled(r, square, g_theme.bad, px(app, UI_RADIUS_MARK), 0, g_theme.bad);
    } else {
        // Send: in the accent color once there is something to send, dim until then.
        RectF b = a->send_button;
        bool ready = agent_enabled(app, "agent-send");
        bool hot = ready && rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
        Color c = ready ? g_theme.accent : g_theme.dim;
        gfx_rect_styled(r, b,
                        color_alpha(c, hot     ? 0.38f
                                       : ready ? 0.2f
                                               : 0.08f),
                        b.w * 0.5f, ui_hair(app),
                        color_alpha(c, hot     ? 1.0f
                                       : ready ? 0.7f
                                               : 0.35f));
        // An arrow pointing up: a stem under a head two strokes wide.
        f32 thick = MAX(1, roundf(px(app, 1.5f))), d = roundf(b.w * 0.2f);
        f32 cx = roundf(b.x + b.w * 0.5f), top = roundf(b.y + b.h * 0.5f - d - thick * 0.5f);
        gfx_rect(r, (RectF){cx - thick * 0.5f, top, thick, 2 * d + thick}, c);
        for (int i = -4; i <= 4; i++) {
            f32 o = d * (f32)i / 4.0f;
            gfx_rect(
                r, (RectF){roundf(cx + o - thick * 0.5f), roundf(top + fabsf(o)), thick, thick}, c);
        }
    }
    if (!buf_len(a->input_buf)) {
        gfx_clip(r, &inner);
        draw_text(r, app->win->ui_fonts, S("Message the agent \xe2\x80\x94 Enter sends"),
                  inner.x + px(app, 10), ui_text_base(app->win->ui_fonts, inner.y, m.line_height),
                  g_theme.dim, inner.x, inner.x + inner.w);
        gfx_clip(r, NULL);
    }
    // A file on its way here, from the tree or from another application.
    if (a->drop_lit) {
        RectF lit = {area.x + px(app, 3), area.y + head_h + px(app, 3), area.w - px(app, 6),
                     area.h - head_h - px(app, 6)};
        gfx_rect_styled(r, lit, color_alpha(g_theme.accent, 0.10f), px(app, UI_RADIUS_CARD),
                        MAX(2, px(app, 2)), g_theme.accent);
        Str hint = S("Drop to add to the message");
        f32 w = text_width(app->win->ui_fonts, hint);
        draw_text(r, app->win->ui_fonts, hint, MAX(lit.x + (lit.w - w) * 0.5f, lit.x + pad),
                  roundf(lit.y + lit.h * 0.4f) + um.baseline, g_theme.accent, lit.x,
                  lit.x + lit.w - pad);
    }
    // The title of a tab dragged follows the pointer.
    if (a->tab_moving) {
        char label[120];
        tab_label(a, a->current, label, sizeof label);
        Str name = str_from_cstr(label);
        f32 w = ceilf(text_width(app->win->ui_fonts, name)) + 2 * px(app, UI_PAD);
        RectF box = {a->tab_x + px(app, 10), a->tab_y + px(app, 10), w,
                     um.line_height + px(app, 8)};
        Color bg = g_theme.tab_active;
        bg.a = 1;
        gfx_rect_styled(r, box, bg, px(app, UI_RADIUS), ui_hair(app), g_theme.popup_border);
        draw_text(r, app->win->ui_fonts, name, box.x + px(app, UI_PAD),
                  box.y + px(app, 4) + um.baseline, g_theme.tab_active_text, box.x, box.x + box.w);
    }
    // An icon says its name and its state, the branch where the thread works and a tab where
    // its thread works, in a small box above the control or under the tab.
    snprintf(a->tip_shown, sizeof a->tip_shown, "%s", tip);
    if (tip[0]) {
        Str text = str_from_cstr(tip);
        f32 w = MIN(ceilf(text_width(app->win->ui_fonts, text)) + px(app, 12),
                    MAX(area.w - px(app, 8), px(app, 20))),
            h = um.line_height + px(app, 6);
        f32 x = CLAMP(tip_at.x, area.x + px(app, 4), MAX(area.x + area.w - w - px(app, 4), area.x));
        f32 top = tip_below ? tip_at.y + tip_at.h + px(app, 4) : tip_at.y - h - px(app, 4);
        RectF box = {roundf(x), roundf(top), w, h};
        gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS), ui_hair(app),
                        g_theme.panel_border);
        draw_text(r, app->win->ui_fonts, text, box.x + px(app, 6), box.y + px(app, 3) + um.baseline,
                  g_theme.text, box.x, box.x + box.w - px(app, 6));
    }
}

// Lights the panel up while a file is dragged over it.
void agent_drop_hover(App *app, bool over) {
    Agent *a = app->agent;
    if (!a || a->drop_lit == over) return;
    a->drop_lit = over;
    app->dirty = true;
}

static int chip_at(const Agent *a, f32 x, f32 y) {
    for (usize i = 0; i < a->attached.len; i++)
        if (rect_contains(a->attached.items[i].chip, x, y)) return (int)i;
    return -1;
}

// Shows what an attachment is of: its file, with its lines selected.
static void open_attachment(App *app, const Attachment *at) {
    FileInfo info = at->path ? os_file_info(at->path) : (FileInfo){0};
    if (!at->path) {
        app_set_status(app, "%s is not part of a file", at->name);
        return;
    }
    Tab *t = info.exists && !info.is_dir ? app_open_path(app, at->path) : NULL;
    if (!t) {
        app_set_status(app, "%s is not there any more", at->path);
        return;
    }
    app->win->focus = FOCUS_EDITOR;
    if (!at->first || t->kind != TAB_TEXT) return;
    // The lines as they are numbered now: the file may have changed since.
    const Rope *text = buf_text(editor_buffer(t->ed));
    u32 rows = rope_offset_to_point(text, rope_len(text)).row + 1;
    u32 first = MIN(at->first, rows), last = CLAMP(at->last, first, rows);
    editor_select(t->ed, rope_line_end(text, last - 1), rope_line_start(text, first - 1));
    app->dirty = true;
}

static int chip_close_at(const Agent *a, f32 x, f32 y) {
    for (usize i = 0; i < a->attached.len; i++)
        if (rect_contains(a->attached.items[i].close, x, y)) return (int)i;
    return -1;
}

// The control of a waiting message under the pointer: 0 nothing, 1 the row
// (edit), 2 send now, 3 take out; *index is the message.
static int queue_at(const Agent *a, f32 x, f32 y, u32 *index) {
    for (u32 i = 0; i < a->queue_shown; i++) {
        if (!rect_contains(a->queue_rows[i], x, y)) continue;
        *index = i;
        return rect_contains(a->queue_close[i], x, y) ? 3
               : rect_contains(a->queue_now[i], x, y) ? 2
                                                      : 1;
    }
    return 0;
}

static int option_at(const Agent *a, f32 x, f32 y) {
    for (u32 i = 0; i < a->option_shown; i++)
        if (rect_contains(a->option_buttons[i], x, y)) return (int)i;
    return -1;
}

// Whether the pointer went onto another of the controls without frames.
bool agent_panel_hover(App *app, f32 x, f32 y) {
    Agent *a = app->agent;
    if (!a) return false;
    u32 queued = 0;
    int part = queue_at(a, x, y, &queued);
    int box = -1, stamp = -1;
    for (u32 i = 0; i < a->boxes_shown && rect_contains(a->list, x, y); i++)
        if (rect_contains(a->boxes[i], x, y)) box = (int)i;
    for (u32 i = 0; i < a->stamps_shown && rect_contains(a->list, x, y); i++)
        if (rect_contains(a->stamps[i], x, y)) stamp = (int)i;
    i32 timed = timed_row_at(a, x, y);
    int now = rect_contains(a->chooser, x, y)         ? 100
              : rect_contains(a->top_button, x, y)    ? 101
              : rect_contains(a->model_button, x, y)  ? 102
              : rect_contains(a->mode_button, x, y)   ? 103
              : rect_contains(a->where_button, x, y)  ? 109
              : rect_contains(a->edit_button, x, y)   ? 103
              : rect_contains(a->undo_button, x, y)   ? 104
              : rect_contains(a->follow_button, x, y) ? 105
              : rect_contains(a->stop_button, x, y)   ? 106
              : rect_contains(a->send_button, x, y)   ? 107
              : part                                  ? 300 + (int)queued * 4 + part
              : chip_close_at(a, x, y) >= 0           ? 200 + chip_close_at(a, x, y)
              : rect_contains(a->code_copy, x, y)     ? 108
              : code_block_at(a, x, y) >= 0           ? 2000 + code_block_at(a, x, y)
              : picture_at(a, x, y) >= 0              ? 3000 + picture_at(a, x, y)
              : card_at(a, x, y) >= 0                 ? 5000 + card_at(a, x, y)
              : stamp >= 0                            ? 4000 + stamp
              : box >= 0                              ? 1000 + box
              : timed >= 0                            ? 10000 + timed
                                                      : option_at(a, x, y);
    bool changed = now != a->hovered;
    a->hovered = now;
    return changed;
}

void agent_panel_click(App *app, const Event *ev) {
    Agent *a = app->agent;
    f32 x = ev->x, y = ev->y;
    app->win->focus = FOCUS_AGENT;
    int tab = -1;
    for (u32 k = 0; k < a->slot_tabs.len; k++)
        if (rect_contains(a->slot_tabs.items[k], x, y)) tab = (int)(a->first_tab + k);
    u32 queued = 0;
    int part = queue_at(a, x, y, &queued);
    if (part) {
        act_agent(app,
                  part == 3   ? AGENT_QUEUE_REMOVE
                  : part == 2 ? AGENT_QUEUE_SEND_NOW
                              : AGENT_QUEUE_EDIT,
                  (int)queued + 1);
    } else if (tab >= 0) {
        RectF b = a->slot_tabs.items[(u32)tab - a->first_tab];
        if (x > b.x + b.w - px(app, 24) || ev->button == 2) {
            slot_close(app, (u32)tab);
        } else {
            slot_switch(app, (u32)tab);
            if (ev->clicks == 2) act_agent(app, AGENT_RENAME_THREAD, 0);
            // It may be on its way to another place of the strip: see agent_panel_drag.
            if (ev->button == 1 && ev->clicks == 1) {
                a->tab_pressed = true;
                a->tab_x0 = x;
                a->tab_y0 = y;
            }
        }
    } else if (rect_contains(a->top_button, x, y)) {
        act_agent(app, AGENT_NEW_THREAD, 0);
    } else if (ev->button == 1 && rect_contains(a->code_copy, x, y) && a->code_copy_block >= 0) {
        act_agent(app, AGENT_COPY_CODE, a->code_copy_block + 1);
    } else if (ev->button == 1 && picture_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPEN_IMAGE, picture_at(a, x, y) + 1);
    } else if (ev->button == 1 && card_at(a, x, y) >= 0) {
        open_card(app, card_at(a, x, y));
    } else if (rect_contains(a->stop_button, x, y)) {
        act_agent(app, AGENT_STOP, 0);
    } else if (rect_contains(a->send_button, x, y)) {
        if (agent_enabled(app, "agent-send")) act_agent(app, AGENT_SEND, 0);
    } else if (chip_close_at(a, x, y) >= 0) {
        act_agent(app, AGENT_REMOVE_ATTACHMENT, chip_close_at(a, x, y) + 1);
    } else if (chip_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPEN_ATTACHMENT, chip_at(a, x, y) + 1);
    } else if (rect_contains(a->attach_button, x, y)) {
        app_run_action(app, "agent-add-file");
    } else if (rect_contains(a->follow_button, x, y)) {
        act_agent(app, AGENT_FOLLOW, 0);
    } else if (rect_contains(a->ask_review, x, y)) {
        app_run_action(app, "review-agent-review");
    } else if (rect_contains(a->ask_explain, x, y)) {
        app_run_action(app, "review-agent-explain");
    } else if (rect_contains(a->chooser, x, y)) {
        choose_what(app, CHOOSE_AGENT);
    } else if (rect_contains(a->model_button, x, y)) {
        choose_what(app, CHOOSE_MODEL);
    } else if (rect_contains(a->mode_button, x, y)) {
        act_agent(app, AGENT_PERMISSION_MODE, 0);
    } else if (rect_contains(a->where_button, x, y)) {
        act_agent(app, AGENT_OPEN_WORKTREE, 0);
    } else if (option_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPTIONS, option_at(a, x, y) + 1);
    } else if (ev->button == 1 && rect_contains(a->edit_button, x, y)) {
        act_agent(app, AGENT_EDIT_MESSAGE, (int)a->edit_note + 1);
    } else if (ev->button == 1 && rect_contains(a->list, x, y) &&
               rect_contains(a->undo_button, x, y)) {
        act_agent(app, AGENT_UNDO_CHANGE, 0);
    } else if (rect_contains(a->review, x, y)) {
        agent_review_open(app);
    } else if (rect_contains(a->accept_all, x, y)) {
        resolve_all(app, true);
    } else if (rect_contains(a->reject_all, x, y)) {
        resolve_all(app, false);
    } else if (ev->button == 1 && rect_contains(a->list, x, y)) {
        list_press(app, ev);
    } else if (rect_contains(a->box, x, y)) {
        a->selected = false;
        eview_mouse_down(&a->input_view, x, y, ev->clicks, false, false);
        eview_mouse_up(&a->input_view);
    }
    app->dirty = true;
}

void agent_panel_scroll(App *app, f64 dy) {
    Agent *a = app->agent;
    a->scroll += dy;
    a->follow = false; // drawing turns it on again at the end
}

void agent_panel_context(App *app, const Event *ev) {
    Agent *a = app->agent;
    TranscriptPoint p;
    a->menu_note = point_at(app, ev->x, ev->y, false, &p) ? p.note + 1 : 0;
    a->menu_code = (u32)(code_block_at(a, ev->x, ev->y) + 1);
    int picture = picture_at(a, ev->x, ev->y);
    snprintf(a->menu_picture, sizeof a->menu_picture, "%s",
             picture >= 0 ? a->pictures[picture].path : "");
    static const MenuRowDef rows[] = {
        {"Copy", "agent-copy"},
        {"Copy Message", "agent-copy-message"},
        {"Copy Code Block", "agent-copy-code"},
        {"Open Image", "agent-open-image"},
        {"Copy Thread", "agent-copy-thread"},
        {"Edit Message", "agent-edit-message"},
        {"Cancel Editing", "agent-edit-cancel"},
        {"Restore Checkpoint", "agent-restore-checkpoint"},
        {"-", ""},
        {"New Thread", "agent-new-thread"},
        {"New Thread in Worktree...", "agent-new-worktree-thread"},
        {"Review Thread's Branch", "agent-review-worktree"},
        {"Take Thread's Work...", "agent-take-work"},
        {"Next Thread", "agent-next-thread"},
        {"Move Thread Left", "agent-move-thread-left"},
        {"Move Thread Right", "agent-move-thread-right"},
        {"Threads...", "agent-threads"},
        {"Next Thread Needing You", "agent-next-attention"},
        {"Rename Thread...", "agent-rename-thread"},
        {"Close Thread", "agent-close-thread"},
        {"Delete Thread...", "agent-delete-thread"},
        {"Stop", "agent-stop"},
        {"Choose Model or Agent...", "agent-choose-model"},
        {"Agent Options...", "agent-options"},
        {"Sign In to Agent...", "agent-sign-in"},
        {"Remove Last Attachment", "agent-remove-attachment"},
        {"Paste as Text", "agent-paste-as-text"},
        {"Go to Last Attachment", "agent-open-attachment"},
        {"Permission Mode...", "agent-permission-mode"},
        {"Profile...", "agent-profile"},
        {"Mention...", "agent-mention"},
        {"Slash Command...", "agent-slash-command"},
        {"Rules Library...", "agent-rules-library"},
        {"Plan Mode On/Off", "agent-toggle-plan-mode"},
        {"Comment on Plan...", "agent-plan-comment"},
        {"Proceed with Plan", "agent-plan-proceed"},
        {"Open Plan", "agent-plan-open"},
        {"Follow Agent On/Off", "agent-follow"},
        {"Undo Agent Change", "agent-undo-change"},
        {"-", ""},
        {"Send Next Queued Message Now", "agent-queue-send-now"},
        {"Edit Last Queued Message", "agent-queue-edit"},
        {"Remove Last Queued Message", "agent-queue-remove"},
        {"Clear Queue", "agent-queue-clear"},
        {"-", ""},
        {"Review Changes", "agent-review-changes"},
        {"Accept All Changes", "agent-accept-all"},
        {"Reject All Changes", "agent-reject-all"},
        {"-", ""},
        {"Inline Completions On/Off", "toggle-inline-completions"},
    };
    menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
}

// A control of the panel by name, for tests (query.c): "stop", "send", "follow", "copy",
// "code-N".
// The marks of time on screen from the top down, and from the left on one row: their
// indexes in a->stamps.
static void stamps_in_order(const Agent *a, u32 order[STAMPS_SHOWN]) {
    for (u32 i = 0; i < a->stamps_shown; i++) {
        u32 k = i;
        RectF r = a->stamps[i];
        for (; k > 0; k--) {
            RectF q = a->stamps[order[k - 1]];
            if (q.y < r.y || (q.y == r.y && q.x <= r.x)) break;
            order[k] = order[k - 1];
        }
        order[k] = i;
    }
}

bool agent_target(App *app, Str name, RectF *out) {
    Agent *a = app->agent;
    // "link:HREF": the first link to HREF on screen, as a plan's card has them.
    if (str_starts_with(name, S("link:"))) {
        Str href = str_sub(name, 5, name.len);
        *out = (RectF){0};
        for (usize i = 0; i < a->rows.len && !out->w; i++) {
            const Row *row = &a->rows.items[i];
            f32 y = a->list.y + (f32)i * a->row_h - (f32)floor(a->scroll);
            if (y < a->list.y || y + a->row_h > a->list.y + a->list.h) continue;
            for (u32 k = 0; k < row->run_count; k++) {
                const MdCellRun *run = &row->runs[k];
                if (!(run->flags & MDC_LINK) || !str_eq(run->href, href)) continue;
                Str text = row_text(a, row);
                f32 left = a->rows_x + (row->kind == NOTE_TOOL   ? a->rows_indent
                                        : row->kind == NOTE_USER ? a->user_indent
                                                                 : 0);
                f32 x0 = text_width(app->win->fonts, str_sub(text, 0, MIN(run->from, text.len)));
                f32 x1 = text_width(app->win->fonts, str_sub(text, 0, MIN(run->to, text.len)));
                *out = (RectF){left + x0, y, MAX(x1 - x0, 1), a->row_h};
                break;
            }
        }
        return out->w > 0;
    }
    // "code-N": the N-th code block on screen; "copy": the Copy button over the one pointed at.
    if (str_starts_with(name, S("code-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->code_blocks_shown ? a->code_blocks[n - 1].rect : (RectF){0};
        return out->w > 0;
    }
    // "image-N": the N-th picture on screen.
    if (str_starts_with(name, S("image-"))) {
        u32 n = 0;
        for (usize i = 6; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->pictures_shown ? a->pictures[n - 1].rect : (RectF){0};
        // Its part in the list, so a click lands on what is seen.
        f32 top = MAX(out->y, a->list.y), bottom = MIN(out->y + out->h, a->list.y + a->list.h);
        out->y = top;
        out->h = MAX(bottom - top, 0);
        return out->w > 0 && out->h > 0;
    }
    // "card-N": the N-th card of an attached file on screen.
    if (str_starts_with(name, S("card-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->cards_shown ? a->cards[n - 1].rect : (RectF){0};
        f32 top = MAX(out->y, a->list.y), bottom = MIN(out->y + out->h, a->list.y + a->list.h);
        out->y = top;
        out->h = MAX(bottom - top, 0);
        return out->w > 0 && out->h > 0;
    }
    // "note-N": the first row of the N-th note of the conversation, when it is on screen.
    if (str_starts_with(name, S("note-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = (RectF){0};
        for (usize i = 0; n && i < a->rows.len; i++) {
            if (a->rows.items[i].blank || a->rows.items[i].note != n - 1) continue;
            f32 y = a->list.y + (f32)i * a->row_h - (f32)floor(a->scroll);
            if (y >= a->list.y && y + a->row_h <= a->list.y + a->list.h)
                *out = (RectF){a->rows_x, y, a->list.x + a->list.w - a->rows_x, a->row_h};
            break;
        }
        return out->w > 0;
    }
    // "time-N": the N-th mark of time on screen, from the top.
    if (str_starts_with(name, S("time-"))) {
        u32 n = 0, order[STAMPS_SHOWN];
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        stamps_in_order(a, order);
        *out = n >= 1 && n <= a->stamps_shown ? a->stamps[order[n - 1]] : (RectF){0};
        return out->w > 0;
    }
    // "thread-N": the tab of the N-th thread, when it is drawn.
    if (str_starts_with(name, S("thread-"))) {
        u32 n = 0;
        for (usize i = 7; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n > a->first_tab && n - 1 - a->first_tab < a->slot_tabs.len
                   ? a->slot_tabs.items[n - 1 - a->first_tab]
                   : (RectF){0};
        return out->w > 0;
    }
    // "queued-N": the text of the N-th waiting message, left of its two buttons.
    if (str_starts_with(name, S("queued-"))) {
        u32 n = 0;
        for (usize i = 7; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = (RectF){0};
        if (n >= 1 && n <= a->queue_shown) {
            *out = a->queue_rows[n - 1];
            out->w = a->queue_now[n - 1].x - out->x;
        }
        return out->w > 0;
    }
    *out = str_eq(name, S("stop"))     ? a->stop_button
           : str_eq(name, S("copy"))   ? a->code_copy
           : str_eq(name, S("send"))   ? a->send_button
           : str_eq(name, S("follow")) ? a->follow_button
           : str_eq(name, S("where"))  ? a->where_button
                                       : (RectF){0};
    return out->w > 0;
}

Editor *agent_editor(App *app) {
    return app->agent->input;
}

bool agent_enabled(App *app, const char *action) {
    Agent *a = app->agent;
    if (!strcmp(action, "agent-move-thread-left")) return a->current > 0;
    if (!strcmp(action, "agent-move-thread-right")) return a->current + 1 < a->slots.len;
    if (!strcmp(action, "agent-plan-open")) return a->meta.plan.text && a->chosen < 0;
    if (!strcmp(action, "agent-plan-revise"))
        return plan_open_now(app, busy(a)) && a->meta.plan.comments.len > 0;
    if (!strcmp(action, "agent-plan-proceed-in-threads"))
        return plan_open_now(app, busy(a)) && delegation_offered(app, &a->meta);
    if (!strncmp(action, "agent-plan-", 11)) return plan_open_now(app, busy(a));
    if (!strcmp(action, "agent-send"))
        return buf_len(a->input_buf) > 0 || a->attached.len > 0 ||
               (waiting_count(a) > 0 && !busy(a));
    if (!strncmp(action, "agent-queue-", 12)) return waiting_count(a) > 0;
    if (!strcmp(action, "agent-copy")) {
        SelRange sel = editor_primary(a->input);
        return (a->selected && a->sel_of == transcript(a)) || sel.start != sel.end;
    }
    if (!strcmp(action, "agent-open-image")) {
        if (a->menu_picture[0]) return true;
        for (usize i = 0; i < a->rows.len; i++)
            if (a->rows.items[i].image) return true;
        return false;
    }
    if (!strcmp(action, "agent-copy-code")) {
        const Transcript *t = transcript(a);
        bool any = a->menu_code != 0;
        for (usize i = t ? t->notes.len : 0; !any && i-- > 0;) {
            if (t->notes.items[i].kind != NOTE_ASSISTANT) continue;
            const ByteBuf *said = &t->notes.items[i].text;
            Str text = {(const char *)said->items, said->len};
            any = str_find(text, S("```")) != STR_NPOS || str_find(text, S("~~~")) != STR_NPOS;
            break;
        }
        return any;
    }
    if (!strcmp(action, "agent-copy-message") || !strcmp(action, "agent-copy-thread"))
        return transcript(a) && transcript(a)->notes.len > 0;
    if (!strcmp(action, "agent-edit-message")) {
        const Transcript *t = transcript(a);
        bool any = false;
        for (usize i = 0; t && i < t->notes.len && !any; i++)
            any = t->notes.items[i].kind == NOTE_USER;
        return any && a->chosen < 0;
    }
    if (!strcmp(action, "agent-edit-cancel")) {
        u32 note;
        return editing_note(a, &note);
    }
    if (!strcmp(action, "agent-stop")) return busy(a);
    if (!strcmp(action, "agent-sign-in"))
        return a->chosen >= 0 && a->acp && acp_auth_count(a->acp) > 0;
    if (!strcmp(action, "agent-undo-change")) {
        Str what, before;
        return transcript(a) && transcript_last_change(transcript(a), &what, &before);
    }
    if (!strcmp(action, "agent-next-attention")) {
        for (u32 k = 0; k < a->slots.len; k++) {
            Slot s = slot_at(a, k);
            if (k != a->current && thread_state_wants_person(slot_state(&s))) return true;
        }
        return false;
    }
    if (!strcmp(action, "agent-open-worktree")) return a->meta.root[0] != 0;
    if (!strcmp(action, "agent-review-worktree") || !strcmp(action, "agent-take-work"))
        return a->meta.worktree[0] != 0 && !a->meta.making;
    if (!strcmp(action, "agent-trust-folder")) return !app->no_project && !a->trusted;
    if (!strcmp(action, "agent-new-worktree-thread")) return !app->no_project;
    if (!strcmp(action, "agent-delete-thread")) {
        const Transcript *t = transcript(a);
        return a->threads_dir && ((t && t->notes.len) || a->meta.saved);
    }
    if (!strcmp(action, "agent-add-selection")) return app_text_tab(app) != NULL;
    if (!strcmp(action, "agent-review-changes") || !strcmp(action, "agent-accept-all") ||
        !strcmp(action, "agent-reject-all") || !strcmp(action, "agent-accept-change") ||
        !strcmp(action, "agent-reject-change"))
        return a->changes.len > 0;
    if (!strcmp(action, "accept-inline-completion") || !strcmp(action, "dismiss-inline-completion"))
        return a->ghost.text != NULL;
    return true;
}

void act_agent(App *app, int what, int b) {
    Agent *a = app->agent;
    switch (what) {
    case AGENT_PANEL:
        app_toggle_side(app, SIDE_AGENT, FOCUS_AGENT);
        break;
    case AGENT_NEW_THREAD:
        // Another tab, as for the terminals; the thread shown goes on in the background.
        slot_new(app);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_set_status(app, a->changes.len ? "a new thread; the proposed changes stay to review"
                                           : "a new thread");
        break;
    case AGENT_CLOSE_THREAD:
        slot_close(app, a->current);
        break;
    case AGENT_NEXT_THREAD:
        slot_switch(app, (a->current + 1) % a->slots.len);
        break;
    case AGENT_MOVE_THREAD_LEFT:
        if (a->current > 0) slot_move(app, a->current, a->current - 1);
        break;
    case AGENT_MOVE_THREAD_RIGHT:
        slot_move(app, a->current, a->current + 1);
        break;
    case AGENT_RENAME_THREAD:
        app_show_side(app, SIDE_AGENT);
        slot_rename(app);
        break;
    case AGENT_THREADS:
        threads_list_open(app);
        break;
    case AGENT_NEW_WORKTREE_THREAD:
        if (app->no_project) {
            app_set_status(app, "open a project first: a worktree is made from its repository");
            break;
        }
        picker_open(app, PICK_INPUT, "Name of the thread (its branch: wye/NAME-...)",
                    worktree_named);
        break;
    case AGENT_OPEN_WORKTREE:
        open_worktree_window(app);
        break;
    case AGENT_REVIEW_WORKTREE:
        work_start(app, WORK_REVIEW);
        break;
    case AGENT_TAKE_WORK:
        work_choose(app);
        break;
    case AGENT_PERMISSION_MODE:
        mode_choose(app);
        break;
    case AGENT_UNDO_CHANGE:
        undo_change(app);
        break;
    case AGENT_PLAN_PROCEED:
        plan_verdict(app, PLAN_VERDICT_PROCEED);
        break;
    case AGENT_PLAN_PROCEED_IN_THREADS:
        plan_verdict(app, PLAN_VERDICT_DELEGATE);
        break;
    case AGENT_PLAN_REVISE:
        plan_verdict(app, PLAN_VERDICT_REVISE);
        break;
    case AGENT_PLAN_COMMENT:
        plan_comment_choose(app);
        break;
    case AGENT_PLAN_OPEN:
        plan_open(app);
        break;
    case AGENT_TOGGLE_PLAN_MODE: {
        ToolMode now = thread_mode(app, &a->meta);
        ToolMode to =
            now == TOOL_MODE_PLAN
                ? (ToolMode)(a->default_mode == TOOL_MODE_PLAN ? TOOL_MODE_ASK : a->default_mode)
                : TOOL_MODE_PLAN;
        mode_set(app, to);
        break;
    }
    case AGENT_TRUST_FOLDER:
        trust_ask(app);
        break;
    case AGENT_NEXT_ATTENTION:
        if (!next_attention(app)) app_set_status(app, "no thread is waiting for you");
        break;
    case AGENT_DELETE_THREAD: {
        static const char *const choices[] = {"Delete", "Keep"};
        char title[160], name[96];
        Slot s = live(a);
        slot_title(&s, name, sizeof name);
        snprintf(title, sizeof title, "Delete the thread \"%s\"? Its conversation is lost.", name);
        snprintf(app->win->asked.thread, sizeof app->win->asked.thread, "%s", a->meta.id);
        app_ask(app, title, choices, 2, delete_answered);
        break;
    }
    case AGENT_SEND:
        send(app);
        break;
    case AGENT_STOP:
        stop(app);
        break;
    case AGENT_QUEUE_SEND_NOW:
        queue_send_now(app, b);
        break;
    case AGENT_QUEUE_EDIT:
        queue_edit(app, b);
        break;
    case AGENT_QUEUE_REMOVE:
        queue_take_out(app, b);
        break;
    case AGENT_QUEUE_CLEAR:
        queue_empty(app);
        break;
    case AGENT_COPY:
        // The conversation's selection, or else the field's.
        if (!copy_selection(app)) app_run_action(app, "copy");
        break;
    case AGENT_COPY_MESSAGE:
        copy_message(app);
        break;
    case AGENT_COPY_CODE:
        copy_code(app, b);
        break;
    case AGENT_OPEN_IMAGE:
        open_picture(app, b);
        break;
    case AGENT_COPY_THREAD:
        copy_thread(app);
        break;
    case AGENT_EDIT_MESSAGE:
        edit_message(app, b);
        break;
    case AGENT_EDIT_CANCEL:
        edit_cancel(app);
        break;
    case AGENT_ADD_SELECTION:
        add_selection(app);
        break;
    case AGENT_FOLLOW:
        follow_set(app, !a->following);
        break;
    case AGENT_REVIEW:
        agent_review_open(app);
        break;
    case AGENT_ACCEPT_HUNK:
    case AGENT_REJECT_HUNK:
        resolve_here(app, what == AGENT_ACCEPT_HUNK);
        break;
    case AGENT_ACCEPT_ALL:
    case AGENT_REJECT_ALL:
        resolve_all(app, what == AGENT_ACCEPT_ALL);
        break;
    case AGENT_ACCEPT_COMPLETION:
        ghost_accept(app);
        break;
    case AGENT_DISMISS_COMPLETION:
        ghost_drop(app);
        break;
    case AGENT_TOGGLE_COMPLETIONS:
        a->completions = !a->completions;
        if (!a->completions) {
            ghost_cancel(&a->ghost);
            ghost_drop(app);
        }
        app_set_status(app, "inline completions %s%s", a->completions ? "on" : "off",
                       a->completions && !completions_usable(a) ? ", but no model can be asked"
                                                                : "");
        break;
    case AGENT_CHOOSE:
        choose(app);
        break;
    case AGENT_OPEN_ATTACHMENT:
        // b: which one, counted from 1; without it, the last one added.
        if (!a->attached.len)
            app_set_status(app, "nothing is attached to the next message");
        else
            open_attachment(
                app, &a->attached.items[b <= 0 || (usize)b > a->attached.len ? a->attached.len - 1
                                                                             : (usize)b - 1]);
        break;
    case AGENT_SIGN_IN:
        if (a->chosen < 0)
            app_set_status(app,
                           "Wye Agent takes its key from the environment: nothing to sign in to");
        else if (!a->acp)
            app_set_status(app, "%s is not running", agent_name(a));
        else if (!acp_auth_count(a->acp))
            app_set_status(app, "%s names no way of signing in from here", agent_name(a));
        else if (!acp_ask_auth(a->acp))
            app_set_status(app, "%s is busy with another question or sign-in", agent_name(a));
        break;
    case AGENT_PASTE_TEXT:
        a->paste_plain = true;
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_run_action(app, "paste");
        a->paste_plain = false;
        break;
    case AGENT_REMOVE_ATTACHMENT:
        // b: which one, counted from 1; without it, the last one added.
        if (!a->attached.len)
            app_set_status(app, "nothing is attached to the next message");
        else if (b <= 0 || (usize)b > a->attached.len)
            attached_remove(a, a->attached.len - 1);
        else
            attached_remove(a, (usize)b - 1);
        break;
    case AGENT_OPTIONS:
        // b: which one, counted from 1; without it, a list of them all.
        if (b > 0)
            use_option(app, (u32)b - 1);
        else
            pick_option(app);
        break;
    default:
        break;
    }
    app->dirty = true;
}

// A whole file joins what the next message carries, as a selection does
// (add_selection): dropped on the panel, dragged there from the file tree, or
// chosen from the list of files. Text goes as text; a document or an archive as its text
// (add_document); a picture, a PDF or any other file that is not text goes as itself
// (add_binary), a picture the same way as one pasted from the clipboard (agent_paste_image).

// PNG, JPEG, GIF or WebP, told by their first bytes, as the models take them; or NULL.
static const char *image_type(Str d) {
    const char *mime = ai_file_mime(S(""), d);
    return ai_mime_is_image(mime) ? mime : NULL;
}

// Whether the next message cannot take this file, sent as itself; the status bar says why.
static bool file_refused(App *app, Str shown, Str bytes, const char *mime) {
    Agent *a = app->agent;
    bool image = ai_mime_is_image(mime);
    u32 files = 0;
    for (usize i = 0; i < a->attached.len; i++) files += a->attached.items[i].data != NULL;
    if (a->chosen >= 0 && a->acp && !acp_takes_file(a->acp, mime)) {
        if (image)
            app_set_status(app, "%s takes no images", agent_name(a));
        else
            app_set_status(app, "%s takes no files but text and pictures: %.*s is %s",
                           agent_name(a), STR_ARG(shown), mime);
    } else if (a->chosen < 0 && a->config.provider == AI_OPENAI) {
        app_set_status(app, image ? "local models get no images: choose Claude Agent, or an "
                                    "Anthropic or Gemini model"
                                  : "local models get no files but text: choose Claude Agent, "
                                    "or an Anthropic or Gemini model");
    } else if (a->chosen < 0 && !ai_provider_takes(a->config.provider, mime)) {
        app_set_status(app,
                       "%.*s is %s: the model takes text, images and PDF files; an external "
                       "agent such as Claude Agent takes any file",
                       STR_ARG(shown), mime);
    } else if (image && bytes.len > MAX_IMAGE) {
        app_set_status(app, "%.*s is over 5 MB, more than a model takes", STR_ARG(shown));
    } else if (!image && bytes.len > MAX_FILE) {
        app_set_status(app, "%.*s is over 20 MB, more than a message takes", STR_ARG(shown));
    } else if (files >= MAX_FILES) {
        app_set_status(app, "at most %d images and files in one message", MAX_FILES);
    } else {
        return false;
    }
    return true;
}

// A file that goes as itself: a picture, a PDF, or any file that is not text. path: its
// absolute path, or NULL for a picture pasted.
static bool add_binary(App *app, Str shown, Str bytes, const char *mime, const char *path) {
    Agent *a = app->agent;
    if (file_refused(app, shown, bytes, mime)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    attached_add(a, shown, S(""));
    if (path) attached_place(a, path, 0, 0);
    Attachment *at = &a->attached.items[a->attached.len - 1];
    at->data = strdup(base64_encode(scratch.arena, bytes).ptr);
    ASSERT(at->data);
    at->mime = mime;
    scratch_end(scratch);
    return true;
}

bool agent_paste_image(App *app, Str bytes) {
    const char *mime = image_type(bytes);
    if (!mime) {
        app_set_status(app, "the clipboard's picture is not PNG, JPEG, GIF or WebP");
        return false;
    }
    // Checked before it is kept, so a picture refused leaves no file behind.
    if (file_refused(app, S("the picture"), bytes, mime)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *ext = !strcmp(mime, "image/png")    ? "png"
                      : !strcmp(mime, "image/jpeg") ? "jpg"
                      : !strcmp(mime, "image/gif")  ? "gif"
                                                    : "webp";
    char name[THREAD_IMAGE_NAME_MAX];
    const char *dir = str_cstr(scratch.arena, pasted_dir(app, scratch.arena));
    bool kept = thread_save_image(dir, bytes, ext, name);
    bool added =
        add_binary(app, kept ? str_from_cstr(name) : S("pasted picture"), bytes, mime, NULL);
    if (added && !kept) app_set_status(app, "the picture could not be kept: it goes, unseen");
    if (added) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
    app->dirty = true;
    return added;
}

// A document (Word, Excel, PowerPoint, OpenDocument, EPUB, RTF) or a ZIP archive goes as its
// text (office/office.h), to every agent alike: the model reads it whoever runs it, and a local
// model or an external agent that takes no such file still gets it. Too long, it goes by path,
// as a long text file does: read_file gives a document's text too.
static bool add_document(App *app, Str shown, const char *path, Str bytes, bool in_project) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    const char *kind = office_kind_name(office_kind(bytes));
    Str text, why;
    bool added = false;
    if (!office_text(scratch.arena, bytes, &text, &why)) {
        app_set_status(app, "cannot read %.*s (%s): %.*s", STR_ARG(shown), kind, STR_ARG(why));
    } else if (a->attached_bytes + text.len <= MAX_ATTACHED) {
        Str fence = office_fence(scratch.arena, text);
        Str block = str_fmt(scratch.arena, "From %.*s (%s, as text):\n%.*smarkdown\n%.*s\n%.*s\n\n",
                            STR_ARG(shown), kind, STR_ARG(fence), STR_ARG(text), STR_ARG(fence));
        attached_add(a, shown, block);
        attached_place(a, path, 0, 0);
        added = true;
    } else if (in_project || a->chosen >= 0) {
        u32 lines = 1;
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        Str block = str_fmt(scratch.arena,
                            "The file %.*s (%s, %u lines as text) goes with this message: it is "
                            "too long to include, read it with your tools.\n\n",
                            STR_ARG(shown), kind, lines);
        attached_add(a, str_fmt(scratch.arena, "%.*s (by path)", STR_ARG(shown)), block);
        attached_place(a, path, 0, 0);
        added = true;
    } else {
        app_set_status(app,
                       "%.*s is more than 64 KB as text and outside the project: Wye Agent cannot "
                       "read it",
                       STR_ARG(shown));
    }
    scratch_end(scratch);
    return added;
}

bool agent_add_file(App *app, const char *path) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str shown = str_from_cstr(path);
    usize root_len = app->root ? strlen(app->root) : 0;
    if (root_len && shown.len > root_len + 1 && !strncmp(path, app->root, root_len) &&
        path[root_len] == '/')
        shown = str_sub(shown, root_len + 1, shown.len);
    // The tree and the list of files name a file from the project's folder.
    bool in_project = shown.ptr != path || (path[0] != '/' && app->root);
    if (path[0] != '/' && app->root)
        path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, path));
    FileInfo info = os_file_info(path);
    Str text = {0};
    bool added = false;
    if (!info.exists) {
        app_set_status(app, "%.*s is not there", STR_ARG(shown));
    } else if (info.is_dir) {
        app_set_status(app, "%.*s is a folder: add the files in it", STR_ARG(shown));
    } else if (!os_read_file(scratch.arena, path, &text)) {
        app_set_status(app, "cannot read %.*s", STR_ARG(shown));
    } else if (office_kind(text) != OFFICE_NONE) {
        added = add_document(app, shown, path, text, in_project);
    } else if (strcmp(ai_file_mime(S(""), text), "application/octet-stream") || !utf8_valid(text) ||
               str_find_char(text, 0) != STR_NPOS) {
        // Told by its first bytes (a picture, a PDF, a sound), or not text: it goes as itself.
        added = add_binary(app, shown, text, ai_file_mime(str_from_cstr(path), text), path);
    } else if (a->attached_bytes + text.len <= MAX_ATTACHED) {
        Str block = str_fmt(scratch.arena, "From %.*s:\n```\n%.*s%s```\n\n", STR_ARG(shown),
                            STR_ARG(text), !text.len || text.ptr[text.len - 1] == '\n' ? "" : "\n");
        attached_add(a, shown, block);
        attached_place(a, path, 0, 0);
        added = true;
    } else if (in_project || a->chosen >= 0) {
        // Too long to go in the message: both Wye's agent and external ones can
        // read the project's files, and an external agent others too, so the
        // message names it instead.
        u32 lines = text.len && text.ptr[text.len - 1] != '\n';
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        Str block = str_fmt(scratch.arena,
                            "The file %.*s (%u lines) goes with this message: it "
                            "is too long to include, read it with your tools.\n\n",
                            STR_ARG(shown), lines);
        attached_add(a, str_fmt(scratch.arena, "%.*s (by path)", STR_ARG(shown)), block);
        attached_place(a, path, 0, 0);
        added = true;
    } else {
        app_set_status(app,
                       "%.*s is more than 64 KB and outside the project: Wye Agent cannot "
                       "read it",
                       STR_ARG(shown));
    }
    if (added) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
    app->dirty = true;
    return added;
}

// --- queries, for tests and scripts -------------------------------------------------------------

bool agent_starting(App *app) {
    Agent *a = app->agent;
    if (!a || !a->acp) return false;
    // One that waits for the person to say how to sign in is not on its way anywhere.
    if (acp_auth_busy(a->acp)) return true;
    return acp_state(a->acp) == ACP_STARTING && !acp_needs_auth(a->acp);
}

bool agent_mcp_starting(App *app) {
    Agent *a = app->agent;
    for (u32 i = 0; a && i < a->server_count; i++)
        if (mcp_state(a->servers[i]) == MCP_STARTING) return true;
    return false;
}

bool agent_changing(App *app) {
    Agent *a = app->agent;
    return a && a->acp && acp_changing(a->acp);
}

bool agent_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error) {
    Agent *a = app->agent;
#define IS(literal) str_eq(name, S(literal))
    u32 k = a->current;
    // "agent.last:2": of the second thread rather than of the one shown.
    usize colon = str_find_char(name, ':');
    if (colon != STR_NPOS) {
        arg = str_sub(name, colon + 1, name.len);
        name = str_sub(name, 0, colon);
    } else {
        arg = S("");
    }
    if (arg.len) {
        u32 n = 0;
        for (usize i = 0; i < arg.len; i++) {
            if (arg.ptr[i] < '0' || arg.ptr[i] > '9' || n > 100000) {
                n = 0;
                break;
            }
            n = n * 10 + (u32)(arg.ptr[i] - '0');
        }
        if (!n || n > a->slots.len) {
            *error = str_fmt(arena, "%.*s: there is no thread %.*s", STR_ARG(name), STR_ARG(arg));
            return false;
        }
        k = n - 1;
    }
    Slot s = slot_at(a, k);
    if (IS("agent.threads")) {
        *out = str_fmt(arena, "%zu", a->slots.len);
    } else if (IS("agent.thread")) {
        char title[96];
        slot_title(&s, title, sizeof title);
        *out = str_dup(arena, str_from_cstr(title));
    } else if (IS("agent.state")) {
        *out = str_dup(arena, str_from_cstr(thread_state_name(slot_state(&s))));
    } else if (IS("agent.states")) {
        Str list = S("");
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot t = slot_at(a, i);
            list = str_fmt(arena, "%.*s%s%s%s", STR_ARG(list), i ? "," : "",
                           i == a->current ? "*" : "", thread_state_name(slot_state(&t)));
        }
        *out = list;
    } else if (IS("agent.attention")) {
        u32 count = 0;
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot t = slot_at(a, i);
            count += thread_state_wants_person(slot_state(&t));
        }
        *out = str_fmt(arena, "%u", count);
    } else if (IS("agent.draft")) {
        *out = slot_draft(a, k, &s, arena);
    } else if (IS("agent.transcript")) {
        const Transcript *t = slot_transcript(&s);
        *out = t ? transcript_markdown(t, arena) : S("");
    } else if (IS("agent.last")) {
        const Transcript *t = slot_transcript(&s);
        *out = S("");
        for (usize i = t ? t->notes.len : 0; i-- > 0;)
            if (t->notes.items[i].kind == NOTE_ASSISTANT) {
                *out = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                            t->notes.items[i].text.len});
                break;
            }
    } else if (IS("agent.shown")) {
        // The last answer as the panel lays it out: in a thread about a review, its cards.
        const Transcript *t = slot_transcript(&s);
        *out = S("");
        for (usize i = t ? t->notes.len : 0; i-- > 0;)
            if (t->notes.items[i].kind == NOTE_ASSISTANT) {
                Str text = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                                t->notes.items[i].text.len});
                const ThreadMeta *m = meta_at(a, k);
                *out = m->review[0] ? review_agent_markdown(app, m->id, (u32)i, text, false, arena)
                                    : text;
                break;
            }
    } else if (IS("agent.attached")) {
        Str list = S("");
        for (usize i = 0; i < a->attached.len; i++)
            list = str_fmt(arena, "%.*s%s%s", STR_ARG(list), i ? "," : "",
                           a->attached.items[i].name ? a->attached.items[i].name : "");
        *out = list;
    } else if (IS("agent.images")) {
        // The pictures drawn in the conversation shown, as of its last frame.
        Str list = S("");
        usize root_len = app->root ? strlen(app->root) : 0;
        for (usize i = 0; i < a->rows.len; i++) {
            const Row *row = &a->rows.items[i];
            if (!row->image || row->image_row) continue;
            Str path = str_from_cstr(row->image);
            if (root_len && path.len > root_len && !strncmp(row->image, app->root, root_len) &&
                path.ptr[root_len] == '/')
                path = str_sub(path, root_len + 1, path.len);
            list = str_fmt(arena, "%.*s%s%.*s", STR_ARG(list), list.len ? "," : "", STR_ARG(path));
        }
        *out = list;
    } else if (IS("agent.cards")) {
        // The cards of attached files in the conversation shown: "name: detail" for each.
        Str list = S("");
        for (usize i = 0; i < a->rows.len; i++) {
            const Row *row = &a->rows.items[i];
            if (!row->card || row->card_row) continue;
            list = str_fmt(arena, "%.*s%s%.*s: %.*s", STR_ARG(list), list.len ? "," : "",
                           STR_ARG(row->card->name), STR_ARG(row->card->detail));
        }
        *out = list;
    } else if (IS("agent.attached-text")) {
        // What the attachments add in front of the next message, as it goes to the agent.
        Str all = S("");
        for (usize i = 0; i < a->attached.len; i++)
            all = str_fmt(arena, "%.*s%s", STR_ARG(all), a->attached.items[i].block);
        *out = all;
    } else if (IS("agent.rules")) {
        // The rules file Wye Agent quotes in the thread's folder; "" for none.
        *out = str_dup(arena,
                       str_from_cstr(rules_shown(app, s.meta.root[0] ? s.meta.root : app->root)));
    } else if (IS("agent.toggles")) {
        // The on/off controls under the message box, in their order: "Name=on:icon" for one
        // shown as an icon, ":text" for one shown by its name.
        Str list = S("");
        u32 n = 0;
        const AcpOption *opts = a->chosen >= 0 && a->acp ? acp_options(a->acp, &n) : NULL;
        for (u32 i = 0; i < MIN(n, ACP_MAX_OPTIONS); i++) {
            int on = toggle_on(&opts[i]);
            if (on < 0) continue;
            list = str_fmt(arena, "%.*s%s=%s:%s,", STR_ARG(list), opts[i].name,
                           opts[i].choices.current == on ? "on" : "off",
                           toggle_icon(opts[i].id, opts[i].name) >= 0 ? "icon" : "text");
        }
        *out = str_fmt(arena, "%.*sFollow=%s:%s", STR_ARG(list), a->following ? "on" : "off",
                       toggle_icon("follow", "Follow") >= 0 ? "icon" : "text");
    } else if (IS("agent.times")) {
        // The marks of time on screen as of the last frame, from the top.
        Str list = S("");
        u32 order[STAMPS_SHOWN];
        stamps_in_order(a, order);
        for (u32 i = 0; i < a->stamps_shown; i++)
            list =
                str_fmt(arena, "%.*s%s%s", STR_ARG(list), i ? " | " : "", a->stamp_text[order[i]]);
        *out = list;
    } else if (IS("agent.following")) {
        *out = a->following ? S("true") : S("false");
    } else if (IS("agent.mark") || IS("agent.tint") || IS("agent.label")) {
        // Of the file in front: the lines where an agent last was in it, from 1, as "3-5";
        // how much of their tint is left, in hundredths; and the label drawn at them.
        Tab *t = app_text_tab(app);
        AgentMark mark;
        bool shown = agent_mark_of(app, t ? t->od : NULL, &mark);
        if (IS("agent.tint"))
            *out = str_fmt(arena, "%d", (int)roundf(mark.tint * 100));
        else if (IS("agent.label"))
            *out = str_dup(arena, str_from_cstr(mark.label));
        else
            *out = shown ? str_fmt(arena, "%u-%u", mark.first + 1, mark.last + 1) : S("");
    } else if (IS("agent.mode")) {
        *out = str_dup(arena, str_from_cstr(tool_mode_name(thread_mode(app, &s.meta))));
    } else if (IS("agent.undo")) {
        // The change of the agent's settings that can be taken back, as the conversation says it.
        const Transcript *t = slot_transcript(&s);
        Str what, before;
        *out = S("");
        if (t && transcript_last_change(t, &what, &before))
            *out = str_dup(arena, (Str){(const char *)array_last(&t->notes).text.items,
                                        array_last(&t->notes).text.len});
    } else if (IS("agent.model")) {
        // What the selector under the field names; "" while there is none to choose.
        const AcpModels *m = s.chosen >= 0 && s.acp ? acp_models(s.acp) : NULL;
        *out = S("");
        if (m && m->current >= 0 && (u32)m->current < m->count)
            *out = str_dup(arena, str_from_cstr(m->items[m->current].name));
        else if (s.chosen < 0)
            *out = str_dup(arena, str_from_cstr(s.config_model));
    } else if (IS("agent.commands")) {
        *out = str_dup(
            arena, str_from_cstr(a->trusted ? (a->sandbox ? "confined" : "not confined") : "none"));
    } else if (IS("agent.branch")) {
        // Its worktree's branch, or that of the worktree its agent made; "" in the project's.
        char branch[160];
        const char *folder;
        bool project = thread_where(app, &s.meta, branch, sizeof branch, &folder) == WHERE_PROJECT;
        *out = str_dup(arena, project ? S("") : str_from_cstr(branch));
    } else if (IS("agent.folder")) {
        *out = str_dup(arena, str_from_cstr(s.meta.seen[0]   ? s.meta.seen
                                            : s.meta.root[0] ? s.meta.root
                                                             : app->root));
    } else if (IS("agent.where")) {
        // What the panel says of where the thread works, under its message box.
        char text[1400];
        where_text(app, &s.meta, text, sizeof text);
        *out = str_dup(arena, str_from_cstr(text));
    } else if (IS("agent.where-label")) {
        *out = str_dup(arena, str_from_cstr(a->where_label));
    } else if (IS("agent.tip")) {
        // The small box over a control or a tab under the pointer, as of the last frame.
        *out = str_dup(arena, str_from_cstr(a->tip_shown));
    } else if (IS("agent.changes")) {
        // The files whose changes this thread proposed, relative to its folder, sorted.
        const char *root = s.meta.root[0] ? s.meta.root : app->root;
        usize n = strlen(root);
        Str list = S("");
        // A deletion is "path (deleted)", a new name "path -> new".
        for (usize i = 0; i < a->changes.len; i++) {
            const Change *c = &a->changes.items[i];
            if (strcmp(c->thread, s.meta.id) || strncmp(c->path, root, n) || c->path[n] != '/')
                continue;
            const char *to =
                c->to && !strncmp(c->to, root, n) && c->to[n] == '/' ? c->to + n + 1 : c->to;
            list =
                str_fmt(arena, "%.*s%s%s%s%s", STR_ARG(list), list.len ? "," : "", c->path + n + 1,
                        c->deleting ? " (deleted)"
                        : to        ? " -> "
                                    : "",
                        to ? to : "");
        }
        *out = list;
    } else if (IS("agent.plan")) {
        *out = str_dup(arena, str_from_cstr(s.meta.plan.text ? s.meta.plan.text : ""));
    } else if (IS("agent.plan_version")) {
        *out = str_fmt(arena, "%u", s.meta.plan.version);
    } else if (IS("agent.plan_approved")) {
        *out = str_fmt(arena, "%u", s.meta.plan.approved);
    } else if (IS("agent.plan_comments")) {
        // Each comment as "STEP:TEXT", STEP from 1, "all" for the whole plan, "earlier" for a
        // step of an earlier version; one per line.
        Str list = S("");
        for (u32 i = 0; i < s.meta.plan.comments.len; i++) {
            i64 step = agent_plan_comment_step(&s.meta.plan, i);
            char where[24];
            if (step == AGENT_PLAN_WHOLE)
                snprintf(where, sizeof where, "all");
            else if (step < 0)
                snprintf(where, sizeof where, "earlier");
            else
                snprintf(where, sizeof where, "%lld", (long long)step + 1);
            list = str_fmt(arena, "%.*s%s%s:%s", STR_ARG(list), i ? "\n" : "", where,
                           s.meta.plan.comments.items[i].text);
        }
        *out = list;
    } else if (IS("agent.parent")) {
        // The title of the thread that delegated this one; "" for none.
        i32 parent = slot_of(a, str_from_cstr(s.meta.parent));
        char title[96] = "";
        if (parent >= 0) {
            Slot p = slot_at(a, (u32)parent);
            slot_title(&p, title, sizeof title);
        } else if (s.meta.parent[0]) {
            snprintf(title, sizeof title, "(closed)");
        }
        *out = str_dup(arena, str_from_cstr(title));
    } else if (IS("agent.delegations")) {
        *out = str_fmt(arena, "%zu", a->delegations.len);
    } else if (IS("agent.queued")) {
        const MessageQueue *q = slot_queue(&s);
        *out = str_fmt(arena, "%zu", q ? q->items.len : 0);
    } else if (IS("agent.kept") || IS("agent.closed")) {
        ThreadSummary *list;
        u32 n = a->threads_dir ? thread_list(a->threads_dir, arena, &list) : 0, closed = 0;
        for (u32 i = 0; i < n; i++) closed += list[i].archived;
        *out = str_fmt(arena, "%u", IS("agent.kept") ? n : closed);
    } else {
        *error = str_fmt(arena, "unknown query \"%.*s\"", STR_ARG(name));
        return false;
    }
    return true;
#undef IS
}

// --- threads for the control socket (control.c)
// ---------------------------------------------------

static i32 slot_of(Agent *a, Str id) {
    for (u32 k = 0; k < a->slots.len; k++)
        if (id.len && str_eq(str_from_cstr(meta_at(a, k)->id), id)) return (i32)k;
    return -1;
}

Str agent_threads_json(App *app, Arena *arena) {
    Agent *a = app->agent;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = slot_at(a, k);
        char title[96];
        slot_title(&s, title, sizeof title);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_str(&w, str_from_cstr(s.meta.id));
        json_key(&w, "title");
        json_write_str(&w, str_from_cstr(title));
        json_key(&w, "state");
        json_write_str(&w, s.meta.making ? S("working")
                                         : str_from_cstr(thread_state_name(slot_state(&s))));
        json_key(&w, "agent");
        json_write_str(&w, s.chosen >= 0 ? str_from_cstr(slot_agent_name(a, &s)) : S("Wye Agent"));
        json_key(&w, "mode");
        json_write_str(&w, str_from_cstr(tool_mode_name(thread_mode(app, &s.meta))));
        // Its worktree's branch and folder, or those of the worktree its agent made.
        char branch[160];
        const char *folder;
        WhereKind where = thread_where(app, &s.meta, branch, sizeof branch, &folder);
        json_key(&w, "branch");
        json_write_str(&w, s.meta.making || where == WHERE_PROJECT ? S("") : str_from_cstr(branch));
        json_key(&w, "folder");
        json_write_str(&w, str_from_cstr(where == WHERE_SEEN ? folder
                                         : s.meta.root[0]    ? s.meta.root
                                                             : app->root));
        json_key(&w, "shown");
        json_write_bool(&w, k == a->current);
        json_end_object(&w);
    }
    json_end_array(&w);
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

bool agent_thread_new(App *app, Str agent, Str worktree, Str prompt, char *id_out, Arena *arena,
                      Str *error) {
    Agent *a = app->agent;
    int wanted = -2; // -2: what the thread shown talks to
    if (agent.len && (str_eq(agent, S("wye")) || str_eq(agent, S("Wye Agent")))) wanted = -1;
    for (u32 i = 0; agent.len && wanted == -2 && i < a->externals.len; i++)
        if (str_eq(agent, str_from_cstr(a->externals.items[i].name))) wanted = (int)i;
    if (agent.len && wanted == -2) {
        *error = str_fmt(arena, "no agent is called \"%.*s\"", STR_ARG(agent));
        return false;
    }
    if (worktree.len && app->no_project) {
        *error = S("no project is open: a worktree is made from its repository");
        return false;
    }
    if (worktree.len)
        worktree_named(app, NULL, worktree);
    else
        slot_new(app);
    if (wanted != -2 && wanted != a->chosen) {
        acp_stop(a->acp);
        a->acp = NULL;
        a->chosen = wanted;
        if (wanted >= 0 && !a->meta.making) start_external(app);
    }
    memcpy(id_out, a->meta.id, sizeof a->meta.id);
    if (prompt.len) {
        if (a->meta.making) {
            a->meta.start_prompt = strndup(prompt.ptr, prompt.len);
            return true;
        }
        return agent_thread_send(app, str_from_cstr(a->meta.id), prompt, arena, error);
    }
    return true;
}

bool agent_thread_send(App *app, Str id, Str text, Arena *arena, Str *error) {
    return agent_thread_send_shown(app, id, text, S(""), arena, error);
}

bool agent_thread_send_shown(App *app, Str id, Str text, Str shown, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) {
        *error = str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id));
        return false;
    }
    if (!str_trim(text).len) {
        *error = S("the message is empty");
        return false;
    }
    ThreadMeta *m = meta_at(a, (u32)k);
    if (m->making) {
        *error = S("its worktree is still being made");
        return false;
    }
    // An external agent that has not started is started as the thread shown.
    Slot peek = slot_at(a, (u32)k);
    if (peek.chosen >= 0 && !peek.acp) {
        slot_switch(app, (u32)k);
        m = meta_at(a, (u32)k); // the thread shown keeps its own elsewhere
    }
    bool current = (u32)k == a->current;
    Slot *s = current ? NULL : &a->slots.items[k];
    int chosen = current ? a->chosen : s->chosen;
    thread_scan(app, m);
    if (m->review[0]) {
        Slot now = slot_at(a, (u32)k);
        text = review_agent_wrap(app, m->review, slot_transcript(&now), text, arena);
    }
    bool sent;
    if (chosen >= 0) {
        if (current) start_external(app);
        AcpAgent *acp = current ? a->acp : s->acp;
        if (!acp) {
            *error =
                str_fmt(arena, "%s is not ready yet", installing(a) ? installing(a) : "the agent");
            return false;
        }
        sent = acp_prompt(acp, text, shown);
    } else {
        AiAgent **thread = current ? &a->thread : &s->thread;
        AiConfig **config = current ? &a->thread_config : &s->thread_config;
        const char *why = current ? unusable(a) : NULL;
        if (why) {
            *error = str_dup(arena, str_from_cstr(why));
            return false;
        }
        if (!*thread)
            *thread =
                new_ai_thread(app, config, current ? NULL : s->config_model, meta_env(app, m));
        sent = ai_agent_send(*thread, text, shown);
    }
    if (!sent) *error = S("the agent cannot be asked now (its queue may be full)");
    if (sent && current) a->follow = true;
    if (sent) a->asked_now = true;
    if (sent && current && a->follow_always) follow_set(app, true);
    app->dirty = true;
    return sent;
}

int agent_thread_state(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) return -1;
    Slot s = slot_at(a, (u32)k);
    return s.meta.making ? THREAD_WORKING : (int)slot_state(&s);
}

bool agent_thread_text(App *app, Str id, bool whole, Arena *arena, Str *out) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) return false;
    Slot s = slot_at(a, (u32)k);
    const Transcript *t = slot_transcript(&s);
    *out = S("");
    if (whole) {
        if (t) *out = transcript_markdown(t, arena);
        return true;
    }
    for (usize i = t ? t->notes.len : 0; i-- > 0;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT || t->notes.items[i].kind == NOTE_ERROR) {
            *out = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                        t->notes.items[i].text.len});
            break;
        }
    return true;
}

// A unified diff of one file, three lines of context around each change. A file renamed (`to`
// not empty) has git's two lines for it first; a file deleted goes to /dev/null.
static Str unified(Arena *arena, Str path, Str to, Str old_text, Str new_text, bool created,
                   bool deleted) {
    Str moved =
        to.len ? str_fmt(arena, "rename from %.*s\nrename to %.*s\n", STR_ARG(path), STR_ARG(to))
               : S("");
    DiffHunks hunks = {0};
    diff_lines(old_text, new_text, &hunks);
    if (!hunks.len) return moved;
    u32 old_n = 0, new_n = 0;
    Str *olds = NULL, *news = NULL;
    for (int side = 0; side < 2; side++) {
        Str text = side ? new_text : old_text;
        u32 n = 0;
        for (usize i = 0; i < text.len; i++) n += text.ptr[i] == '\n';
        if (text.len && text.ptr[text.len - 1] != '\n') n++;
        Str *lines = arena_alloc_n(arena, Str, n + 1);
        u32 k = 0;
        for (usize at = 0; at < text.len && k < n;) {
            usize eol = at;
            while (eol < text.len && text.ptr[eol] != '\n') eol++;
            lines[k++] = str_sub(text, at, eol);
            at = eol + 1;
        }
        if (side)
            news = lines, new_n = n;
        else
            olds = lines, old_n = n;
    }
    Str target = to.len ? to : path;
    Str out = str_fmt(arena, "%.*s--- %s%.*s\n+++ %s%.*s\n", STR_ARG(moved),
                      created ? "/dev/null" : "a/", created ? 0 : (int)path.len, path.ptr,
                      deleted ? "/dev/null" : "b/", deleted ? 0 : (int)target.len, target.ptr);
    const u32 ctx = 3;
    for (usize h = 0; h < hunks.len;) {
        // Hunks closer than twice the context go together.
        usize last = h;
        while (last + 1 < hunks.len &&
               hunks.items[last + 1].old_start <=
                   hunks.items[last].old_start + hunks.items[last].old_count + 2 * ctx)
            last++;
        DiffHunk first = hunks.items[h], end = hunks.items[last];
        u32 os = first.old_start > ctx ? first.old_start - ctx : 0;
        u32 ns = first.new_start - (first.old_start - os);
        u32 oe = MIN(end.old_start + end.old_count + ctx, old_n);
        u32 ne = end.new_start + end.new_count + (oe - (end.old_start + end.old_count));
        out = str_fmt(arena, "%.*s@@ -%u,%u +%u,%u @@\n", STR_ARG(out), os + (oe > os), oe - os,
                      ns + (ne > ns), ne - ns);
        u32 o = os;
        for (usize k = h; k <= last; k++) {
            DiffHunk d = hunks.items[k];
            for (; o < d.old_start; o++)
                out = str_fmt(arena, "%.*s %.*s\n", STR_ARG(out), STR_ARG(olds[o]));
            for (u32 i = 0; i < d.old_count; i++)
                out = str_fmt(arena, "%.*s-%.*s\n", STR_ARG(out), STR_ARG(olds[d.old_start + i]));
            for (u32 i = 0; i < d.new_count; i++)
                out = str_fmt(arena, "%.*s+%.*s\n", STR_ARG(out), STR_ARG(news[d.new_start + i]));
            o = d.old_start + d.old_count;
        }
        for (; o < oe; o++) out = str_fmt(arena, "%.*s %.*s\n", STR_ARG(out), STR_ARG(olds[o]));
        h = last + 1;
    }
    array_free(&hunks);
    return out;
}

bool agent_thread_diff(App *app, Str id, Arena *arena, Str *out) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) return false;
    ThreadMeta *m = meta_at(a, (u32)k);
    const char *root = m->root[0] ? m->root : app->root;
    usize n = strlen(root);
    *out = S("");
    for (usize i = 0; i < a->changes.len; i++) {
        const Change *c = &a->changes.items[i];
        if (strcmp(c->thread, m->id) != 0) continue;
        OpenDoc *od = app_find_doc(app, c->path);
        if (!od) continue;
        Str path = str_from_cstr(c->path), to = str_from_cstr(c->to ? c->to : "");
        if (!strncmp(c->path, root, n) && c->path[n] == '/') path = str_sub(path, n + 1, path.len);
        if (c->to && !strncmp(c->to, root, n) && c->to[n] == '/') to = str_sub(to, n + 1, to.len);
        // A deletion removes what is on disk, whatever was proposed for it before.
        Str now = c->deleting ? S("") : rope_to_str(buf_text(od->doc->buf), arena);
        *out = str_concat(
            arena, *out,
            unified(arena, path, to, str_from_cstr(c->base), now, c->created, c->deleting));
    }
    return true;
}

bool agent_thread_stop(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) return false;
    if ((u32)k == a->current) {
        stop(app);
    } else {
        Slot *s = &a->slots.items[k];
        if (s->thread) ai_agent_stop(s->thread);
        if (s->acp) acp_cancel(s->acp);
    }
    return true;
}

bool agent_thread_answer(App *app, Str id, bool allow, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    if (k < 0) {
        *error = str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id));
        return false;
    }
    Slot s = slot_at(a, (u32)k);
    if (!slot_asking(&s)) {
        *error = S("the thread asks nothing");
        return false;
    }
    if ((u32)k == a->current && a->asking && app->win->picker.open) picker_close(app);
    if ((u32)k == a->current) a->asking = false;
    if (s.chosen < 0) {
        ai_agent_answer(s.thread, ai_agent_question(s.thread)->request, allow);
        return true;
    }
    const AcpQuestion *q = acp_question(s.acp);
    const char *pick = NULL;
    for (u32 i = 0; i < q->count && !pick; i++)
        if (!strncmp(q->options[i].kind, allow ? "allow" : "reject", allow ? 5 : 6))
            pick = q->options[i].id;
    acp_answer(s.acp, pick);
    return true;
}

bool agent_thread_set_mode(App *app, Str id, Str mode, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = slot_of(a, id);
    ToolMode m;
    if (k < 0 || !tool_mode_parse(mode, &m)) {
        *error = k < 0 ? str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id))
                       : S("a mode is ask, auto or plan");
        return false;
    }
    ThreadMeta *meta = meta_at(a, (u32)k);
    snprintf(meta->mode, sizeof meta->mode, "%s", tool_mode_name(m));
    env_apply(app, meta);
    return true;
}

// --- a thread about a review (review_agent.c) -------------------------------------------------

// The last thread opened about a review, if one is open.
static i32 review_slot(Agent *a, const char *spec) {
    i32 found = -1;
    for (u32 k = 0; a && k < a->slots.len; k++)
        if (!strcmp(meta_at(a, k)->review, spec)) found = (i32)k;
    return found;
}

bool agent_find_review_thread(App *app, const char *spec, char *id_out) {
    Agent *a = app->agent;
    i32 k = review_slot(a, spec);
    if (k < 0) return false;
    memcpy(id_out, meta_at(a, (u32)k)->id, sizeof a->meta.id);
    return true;
}

bool agent_review_thread(App *app, const char *spec, bool create, char *id_out) {
    Agent *a = app->agent;
    if (!a) return false;
    i32 found = review_slot(a, spec);
    if (found < 0 && !create) return false;
    if (found < 0) {
        // A thread of its own, which only reads: nothing of the project is changed or run.
        const Transcript *t = transcript(a);
        bool empty = (!t || !t->notes.len) && !a->meta.review[0] && !a->meta.root[0] &&
                     !buf_len(a->input_buf) && !a->attached.len;
        if (!empty) slot_new(app);
        snprintf(a->meta.review, sizeof a->meta.review, "%s", spec);
        snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(TOOL_MODE_PLAN));
        a->meta.proposals[0] = 0;
        env_apply(app, &a->meta);
        char name[64];
        snprintf(name, sizeof name, "Review: %.50s", spec);
        snprintf(a->thread_name, sizeof a->thread_name, "%s", name);
        found = (i32)a->current;
    } else {
        slot_switch(app, (u32)found);
    }
    memcpy(id_out, a->meta.id, sizeof a->meta.id);
    app_show_side(app, SIDE_AGENT);
    app->dirty = true;
    return true;
}

const Transcript *agent_thread_transcript(App *app, Str id, bool *working) {
    Agent *a = app->agent;
    i32 k = a ? slot_of(a, id) : -1;
    if (k < 0) return NULL;
    Slot s = slot_at(a, (u32)k);
    if (working) *working = slot_busy(&s);
    const Transcript *t = slot_transcript(&s);
    // A thread read back from disk has its transcript in its meta, here in the copy `s`,
    // which is gone on return: the slot's own is the one to give.
    if (t == &s.meta.history) t = &meta_at(a, (u32)k)->history;
    return t;
}

char *agent_thread_proposals(App *app, Str id, usize *cap) {
    Agent *a = app->agent;
    i32 k = a ? slot_of(a, id) : -1;
    if (k < 0) return NULL;
    ThreadMeta *m = meta_at(a, (u32)k);
    *cap = sizeof m->proposals;
    return m->proposals;
}

// --- the plan written in plan mode (ai/agent_plan.h) ------------------------------------------

// write_plan of the thread whose tools these are: the plan is kept with it, shown under the
// call that wrote it.
static const char *plan_write(void *user, Str plan) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    i32 k = slot_of(a, str_from_cstr(ctx->id));
    if (k < 0) return "the thread is gone";
    Slot s = slot_at(a, (u32)k);
    const Transcript *t = slot_transcript(&s);
    // The call's note was added just before it started: the last one of write_plan.
    Str call = S("");
    for (usize i = t ? t->notes.len : 0; i-- > 0 && !call.len;) {
        const Note *n = &t->notes.items[i];
        if (n->kind == NOTE_TOOL && n->text.len >= 10 && !memcmp(n->text.items, "write_plan", 10))
            call = str_from_cstr(n->id);
    }
    ThreadMeta *m = meta_at(a, (u32)k);
    const char *why = NULL;
    if (!agent_plan_write(&m->plan, plan, call, &why)) return why;
    m->plan_revision++;
    app->dirty = true;
    return NULL;
}

// Whether the plan of the thread shown takes comments and a verdict now: the newest version,
// not carried out yet, and nothing under way.
static bool plan_open_now(App *app, bool working) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    return p->text && p->approved != p->version && !working && a->chosen < 0;
}

// Why the plan of the thread shown cannot take a comment or a verdict now; NULL when it can.
static const char *plan_closed(App *app) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    if (!p->text || a->chosen >= 0)
        return "this thread has no plan: Wye Agent writes one in plan mode";
    if (p->approved == p->version) return "this plan was approved already";
    if (busy(a)) return "the agent is at work: wait for it, or stop it";
    return NULL;
}

static void plan_verdict(App *app, AgentPlanVerdict verdict) {
    Agent *a = app->agent;
    AgentPlan *p = &a->meta.plan;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    if (verdict == PLAN_VERDICT_REVISE && !p->comments.len) {
        app_set_status(app, "comment on the plan first: Revise sends the comments");
        return;
    }
    if (verdict == PLAN_VERDICT_DELEGATE && !delegation_offered(app, &a->meta)) {
        app_set_status(app, "this thread cannot delegate (ai.max_delegates, or it was delegated)");
        return;
    }
    // Carried out: the thread leaves plan mode for the default, as Plan Mode On/Off does.
    if (verdict != PLAN_VERDICT_REVISE && thread_mode(app, &a->meta) == TOOL_MODE_PLAN)
        mode_set(app,
                 (ToolMode)(a->default_mode == TOOL_MODE_PLAN ? TOOL_MODE_ASK : a->default_mode));
    ArenaMark scratch = scratch_begin(NULL);
    Str message = agent_plan_feedback(p, scratch.arena, verdict);
    Str why = S("");
    if (agent_thread_send(app, str_from_cstr(a->meta.id), message, scratch.arena, &why)) {
        agent_plan_sent(p, verdict);
        a->meta.plan_revision++;
        app_set_status(app, "%s",
                       verdict == PLAN_VERDICT_REVISE ? "the plan goes back with your comments"
                       : verdict == PLAN_VERDICT_DELEGATE
                           ? "the plan is carried out, its independent steps in threads"
                           : "the plan is carried out");
    } else {
        app_set_status(app, "%.*s", STR_ARG(why));
    }
    scratch_end(scratch);
    app->dirty = true;
}

static void plan_commented(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Agent *a = app->agent;
    const char *closed = plan_closed(app), *why = NULL;
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    if (!agent_plan_comment(&a->meta.plan, a->plan_step, text, &why)) {
        app_set_status(app, "%s", why);
        return;
    }
    a->meta.plan_revision++;
    app->dirty = true;
}

// A comment on step `step` (from 0) or on AGENT_PLAN_WHOLE, asked for in the picker's field.
static void plan_comment_on(App *app, u32 step) {
    Agent *a = app->agent;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    Str plan = str_from_cstr(a->meta.plan.text);
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    if (step != AGENT_PLAN_WHOLE && step >= n) {
        app_set_status(app, "the plan has no step %u", step + 1);
        return;
    }
    char title[300];
    if (step == AGENT_PLAN_WHOLE)
        snprintf(title, sizeof title, "Comment on the whole plan");
    else
        snprintf(title, sizeof title, "Comment on step %u: %.*s", step + 1,
                 STR_ARG(agent_plan_step_title(plan, steps[step])));
    a->plan_step = step;
    picker_open(app, PICK_INPUT, title, plan_commented);
}

static void plan_step_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    plan_comment_on(app, (u32)item->ref);
}

// agent-plan-comment: the step first, from a list, then the comment.
static void plan_comment_choose(App *app) {
    Agent *a = app->agent;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    Str plan = str_from_cstr(a->meta.plan.text);
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%u. %.*s", i + 1,
                 STR_ARG(agent_plan_step_title(plan, steps[i])));
        array_push(&app->win->picker.all, item);
    }
    PickItem whole = {.ref = AGENT_PLAN_WHOLE};
    snprintf(whole.label, sizeof whole.label, "The whole plan");
    array_push(&app->win->picker.all, whole);
    picker_open_list(app, "Comment on which step of the plan...", plan_step_chosen);
}

static bool refuse_plan_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "a plan is commented on in the agent panel, not edited");
    return false;
}

// The plan of the thread shown as a document of its own, read as Markdown (its diagrams drawn).
// A tab of the same version already open is shown again.
static void plan_open(App *app) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    if (!p->text || a->chosen >= 0) {
        app_set_status(app, "this thread has no plan: Wye Agent writes one in plan mode");
        return;
    }
    char name[96], title[160];
    Slot s = live(a);
    slot_title(&s, name, sizeof name);
    snprintf(title, sizeof title, "Plan %u: %s", p->version, name);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->path || !od->title || strcmp(od->title, title) != 0 || !od->views) continue;
        Tab *shown = app_doc_tab(app, od, false, false);
        if (shown) {
            app_reveal_tab(app, shown);
            app->win->focus = FOCUS_EDITOR;
            return;
        }
    }
    OpenDoc *od = app_add_revision(app, str_from_cstr(p->text), title, "plan.md");
    buf_set_edit_filter(od->doc->buf, refuse_plan_edit, app);
    Tab *t = app_show_doc(app, od);
    if (t && t->kind == TAB_TEXT) markdown_toggle(app, t);
    app->win->focus = FOCUS_EDITOR;
}

// A link of the plan's card: "comment:N", "comment:all", "remove:K", "revise", "proceed",
// "delegate" or "open".
static void plan_link(App *app, Str what) {
    Agent *a = app->agent;
    if (str_eq(what, S("open"))) {
        plan_open(app);
    } else if (str_eq(what, S("proceed"))) {
        plan_verdict(app, PLAN_VERDICT_PROCEED);
    } else if (str_eq(what, S("delegate"))) {
        plan_verdict(app, PLAN_VERDICT_DELEGATE);
    } else if (str_eq(what, S("revise"))) {
        plan_verdict(app, PLAN_VERDICT_REVISE);
    } else if (str_eq(what, S("comment:all"))) {
        plan_comment_on(app, AGENT_PLAN_WHOLE);
    } else if (str_starts_with(what, S("comment:")) || str_starts_with(what, S("remove:"))) {
        bool remove = what.ptr[0] == 'r';
        Str number = str_sub(what, remove ? 7 : 8, what.len);
        u32 n = 0;
        for (usize i = 0; i < number.len && i < 6 && number.ptr[i] >= '0' && number.ptr[i] <= '9';
             i++)
            n = n * 10 + (u32)(number.ptr[i] - '0');
        if (!n) return;
        if (!remove) {
            plan_comment_on(app, n - 1);
        } else if (!plan_closed(app) && agent_plan_uncomment(&a->meta.plan, n - 1)) {
            a->meta.plan_revision++;
            app->dirty = true;
        }
    }
}

// --- delegation (the delegate tool) -----------------------------------------------------------

static bool delegation_offered(App *app, const ThreadMeta *m) {
    return app->agent->max_delegates > 0 && !m->parent[0];
}

static Delegation *delegation_of(Agent *a, u64 handle, usize *index) {
    for (usize i = 0; a && i < a->delegations.len; i++)
        if (a->delegations.items[i].handle == handle) {
            if (index) *index = i;
            return &a->delegations.items[i];
        }
    return NULL;
}

static void delegation_remove(Agent *a, usize i) {
    free(a->delegations.items[i].task);
    array_remove(&a->delegations, i);
}

static u64 delegate_start(void *user, const ToolDelegation *d, const char **error) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    u32 at_work = 0;
    for (usize i = 0; i < a->delegations.len; i++)
        at_work += !strcmp(a->delegations.items[i].parent, ctx->id) &&
                   a->delegations.items[i].phase != DELEGATION_CANCELLED;
    if (at_work >= a->max_delegates) {
        *error = "as many delegated threads as ai.max_delegates allows are at work: wait for their "
                 "results, then delegate again or do it yourself";
        return 0;
    }
    if (d->worktree.len && app->no_project) {
        *error = "no project is open: a worktree is made from its repository";
        return 0;
    }
    Delegation dl = {.handle = ++a->delegation_handles, .mode = d->mode};
    memcpy(dl.parent, ctx->id, sizeof dl.parent);
    snprintf(dl.title, sizeof dl.title, "%.*s", STR_ARG(d->title));
    snprintf(dl.worktree, sizeof dl.worktree, "%.*s", STR_ARG(d->worktree));
    dl.task = strndup(d->task.ptr, d->task.len);
    ASSERT(dl.task);
    array_push(&a->delegations, dl);
    app->dirty = true;
    return dl.handle;
}

// What the delegated thread said last, for the model of the thread that asked.
static Str delegation_result(App *app, const Delegation *dl, const Slot *s, Arena *arena,
                             bool *is_error) {
    Agent *a = app->agent;
    const Transcript *t = slot_transcript(s);
    const Note *last = t && t->notes.len ? &array_last(&t->notes) : NULL;
    Str said = S("");
    for (usize i = t ? t->notes.len : 0; i-- > 0 && !said.len;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT)
            said = (Str){(const char *)t->notes.items[i].text.items, t->notes.items[i].text.len};
    *is_error = true;
    if (!last)
        return str_fmt(arena,
                       "The thread \"%s\" did not start: its worktree could not be made, or its "
                       "message could not be sent.",
                       dl->title);
    Str text = {(const char *)last->text.items, last->text.len};
    if (last->kind == NOTE_ERROR)
        return str_fmt(arena, "The thread \"%s\" failed: %.*s", dl->title, STR_ARG(text));
    if (last->kind == NOTE_INFO && str_eq(text, S("Stopped.")))
        return str_fmt(arena, "The person stopped the thread \"%s\" before it finished.",
                       dl->title);
    *is_error = false;
    Str out = str_fmt(arena, "The thread \"%s\" finished.", dl->title);
    if (s->meta.worktree[0])
        out = str_fmt(arena, "%.*s It worked in its own worktree, %s, on the branch %s.",
                      STR_ARG(out), s->meta.root, s->meta.branch);
    const char *root = s->meta.root[0] ? s->meta.root : app->root;
    usize n = strlen(root);
    Str files = S("");
    for (usize i = 0; i < a->changes.len; i++) {
        const Change *c = &a->changes.items[i];
        if (strcmp(c->thread, s->meta.id) != 0) continue;
        const char *path =
            !strncmp(c->path, root, n) && c->path[n] == '/' ? c->path + n + 1 : c->path;
        files = str_fmt(arena, "%.*s%s%s", STR_ARG(files), files.len ? ", " : "", path);
    }
    if (files.len)
        out = str_fmt(arena,
                      "%.*s It proposed changes to %.*s, which the person reviews: they are not "
                      "saved yet.",
                      STR_ARG(out), STR_ARG(files));
    return str_fmt(arena, "%.*s\n\nIts last answer:\n\n%.*s", STR_ARG(out),
                   STR_ARG(said.len ? said : S("(none)")));
}

static bool delegate_poll(void *user, u64 handle, Arena *arena, Str *result, bool *is_error) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    usize index;
    Delegation *dl = delegation_of(a, handle, &index);
    if (!dl) {
        *result = S("The delegated thread was lost.");
        *is_error = true;
        return true;
    }
    if (dl->phase == DELEGATION_ASKED) return false;
    if (dl->error[0]) {
        *result =
            str_fmt(arena, "The thread \"%s\" could not be started: %s", dl->title, dl->error);
        *is_error = true;
        delegation_remove(a, index);
        return true;
    }
    i32 k = slot_of(a, str_from_cstr(dl->child));
    if (k < 0) {
        *result =
            str_fmt(arena, "The person closed the thread \"%s\" before it finished.", dl->title);
        *is_error = true;
        delegation_remove(a, index);
        return true;
    }
    Slot s = slot_at(a, (u32)k);
    if (s.meta.making || slot_busy(&s) || slot_asking(&s)) return false;
    *result = delegation_result(app, dl, &s, arena, is_error);
    delegation_remove(a, index);
    return true;
}

static void delegate_cancel(void *user, u64 handle) {
    ThreadCtx *ctx = user;
    Agent *a = ctx->app->agent;
    usize index;
    Delegation *dl = delegation_of(a, handle, &index);
    if (!dl) return;
    if (dl->phase == DELEGATION_ASKED)
        delegation_remove(a, index); // never made
    else
        dl->phase = DELEGATION_CANCELLED; // its turn stops at the next tick
}

// Makes the threads asked for and stops those given up, outside any agent's poll.
static void delegations_tick(App *app) {
    Agent *a = app->agent;
    for (usize i = 0; i < a->delegations.len;) {
        Delegation *dl = &a->delegations.items[i];
        if (dl->phase == DELEGATION_CANCELLED) {
            if (dl->child[0]) agent_thread_stop(app, str_from_cstr(dl->child));
            delegation_remove(a, i);
            continue;
        }
        if (dl->phase == DELEGATION_ASKED) {
            dl->phase = DELEGATION_RUNNING;
            i32 parent = slot_of(a, str_from_cstr(dl->parent));
            if (parent < 0) {
                snprintf(dl->error, sizeof dl->error, "the thread that asked is gone");
                i++;
                continue;
            }
            Slot like = slot_at(a, (u32)parent);
            like.chosen = -1; // Wye Agent, with the model of the thread that asked
            u32 k = dl->worktree[0] ? worktree_slot(app, str_from_cstr(dl->worktree), &like)
                                    : slot_add(a, &like);
            dl = &a->delegations.items[i];
            Slot *s = &a->slots.items[k];
            snprintf(s->name, sizeof s->name, "%s", dl->title);
            memcpy(s->meta.parent, dl->parent, sizeof s->meta.parent);
            snprintf(s->meta.mode, sizeof s->meta.mode, "%s", tool_mode_name((ToolMode)dl->mode));
            memcpy(dl->child, s->meta.id, sizeof dl->child);
            if (s->meta.making) {
                s->meta.start_prompt = strdup(dl->task);
                ASSERT(s->meta.start_prompt);
            } else {
                ArenaMark scratch = scratch_begin(NULL);
                Str why = S("");
                if (!agent_thread_send(app, str_from_cstr(dl->child), str_from_cstr(dl->task),
                                       scratch.arena, &why))
                    snprintf(dl->error, sizeof dl->error, "%.*s", STR_ARG(why));
                scratch_end(scratch);
            }
            app->dirty = true;
        }
        i++;
    }
}

Str agent_last_answer(App *app, Arena *arena) {
    const Transcript *t = app->agent ? transcript(app->agent) : NULL;
    for (usize i = t ? t->notes.len : 0; i-- > 0;) {
        const Note *n = &t->notes.items[i];
        if (n->kind == NOTE_ASSISTANT)
            return str_dup(arena, (Str){(const char *)n->text.items, n->text.len});
    }
    return S("");
}

void agent_focus_field(App *app) {
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app->dirty = true;
}

// --- checkpoints (agent_context.c keeps them) ------------------------------------------------

const char *agent_shown_thread(App *app) {
    return app->agent ? app->agent->meta.id : "";
}

bool agent_menu_user_note(App *app, u32 *note) {
    Agent *a = app->agent;
    const Transcript *t = a ? transcript(a) : NULL;
    if (!t) return false;
    u32 n = a->menu_note;
    a->menu_note = 0;
    if (n && n - 1 < t->notes.len && t->notes.items[n - 1].kind == NOTE_USER) {
        *note = n - 1;
        return true;
    }
    for (usize i = t->notes.len; i-- > 0;)
        if (t->notes.items[i].kind == NOTE_USER) {
            *note = (u32)i;
            return true;
        }
    return false;
}

bool agent_restore_file(App *app, const CheckpointFile *f) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, f->path);
    OpenDoc *od = app_find_doc(app, path);
    if (!od && os_file_info(path).exists) od = app_load_doc(app, path);
    Change *c = change_for(a, path);
    if (!od || od->multi || od->title) {
        scratch_end(scratch);
        return !f->existed; // a file made since and already gone: nothing to put back
    }
    u32 at, end;
    if (set_text(app, od, f->existed ? f->text : S(""), &at, &end)) mark_written(app, od, at, end);
    if (c) {
        c->deleting = f->deleting;
        free(c->to);
        c->to = f->to.len ? strndup(f->to.ptr, f->to.len) : NULL;
        a->review_stale = true;
    }
    app->dirty = true;
    scratch_end(scratch);
    return true;
}

// --- the threads' browsers (agent_browser.c) ---------------------------------------------------

const ToolEnv *agent_thread_env(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = a ? slot_of(a, id) : -1;
    if (k < 0) return NULL;
    ThreadMeta *m = meta_at(a, (u32)k);
    ToolEnv *env = meta_env(app, m);
    env_apply(app, m);
    return env;
}

u32 agent_browser_threads(App *app, AgentBrowserThread *out, u32 cap) {
    Agent *a = app->agent;
    u32 n = 0;
    for (u32 k = 0; a && k < a->slots.len && n < cap; k++) {
        ThreadMeta *m = meta_at(a, k);
        Browser *b = m->web ? web_thread_browser_peek(m->web->thread) : NULL;
        if (!b) continue;
        Slot s = slot_at(a, k);
        AgentBrowserThread *t = &out[n++];
        *t = (AgentBrowserThread){.browser = b,
                                  .current = k == a->current,
                                  .working = slot_busy(&s),
                                  .dir = m->web->browser_dir};
        snprintf(t->id, sizeof t->id, "%s", m->id);
        slot_title(&s, t->title, sizeof t->title);
    }
    return n;
}

void agent_browser_close_of(App *app, const char *id) {
    ThreadMeta *m = app->agent ? meta_of_id(app->agent, id) : NULL;
    if (m && m->web) web_thread_browser_close(m->web->thread);
}

void agent_browser_note(App *app, const char *id, Str text) {
    Agent *a = app->agent;
    for (u32 k = 0; a && k < a->slots.len; k++) {
        if (strcmp(meta_at(a, k)->id, id) != 0) continue;
        Slot s = slot_at(a, k);
        if (s.thread) {
            ai_agent_note(s.thread, text);
        } else if (s.acp) {
            Transcript *t = acp_transcript(s.acp);
            transcript_add(t, NOTE_INFO, text);
            t->revision++;
        }
        app->dirty = true;
    }
}

const char *agent_current_thread(App *app) {
    return app->agent ? app->agent->meta.id : "";
}

bool agent_following(App *app) {
    return app->agent && app->agent->following;
}
