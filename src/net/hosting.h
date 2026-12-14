// net/hosting: the service a repository is hosted on: its pull requests, their checks, the
// review comments and the "viewed" marks. Headless. One provider is implemented, in
// hosting_github.c; nothing here names it.
//
// Three layers:
//   pure      hosting_remote_parse, hosting_log_refs, hosting_threads, the summaries: no I/O
//   requests  hosting_req_* fill a HostRequest (method, URL, body) and hosting_parse_* read the
//             answer to it: no I/O either, so both are tested and fuzzed without a network
//   blocking  hosting_fetch_* and the other verbs do the exchanges of one question and return
//             when it is answered. They block: call them from the thread pool, with an arena
//             of that job.
//
// Everything the service sends is untrusted: answers are bounded (HOST_MAX_*), every field is
// checked, and a failure is `false` with *error set in the caller's arena. The token is sent
// only where hosting_token_allowed says so and is never part of an error.
//
// Results are allocated in the arena given; a Str of a result never points into the answer.
// hosting_log_refs is the exception: its paths point into the log it was given.
#ifndef WYE_NET_HOSTING_H
#define WYE_NET_HOSTING_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define HOST_MAX_RESPONSE MB(8) // one JSON answer
#define HOST_MAX_LOG MB(4)      // a job's log: the end of a longer one is kept
#define HOST_MAX_PULLS 300
#define HOST_MAX_REVIEWERS 32 // of one pull request
#define HOST_MAX_CHECKS 300
#define HOST_MAX_COMMENTS 2000
#define HOST_MAX_FILES 3000 // files of a pull request with a viewed state
#define HOST_MAX_LOG_REFS 4096
#define HOST_MAX_DRAFTS 500   // inline comments of one review
#define HOST_MAX_TEXT KB(256) // a body: of a pull request, of a comment
#define HOST_MAX_NAME 1024    // a title, a path, a ref, a login, a URL
#define HOST_MAX_TOKEN 512    // a token longer than this is not one
#define HOST_PAGE 100         // items asked for at a time
#define HOST_DEFAULT_TIMEOUT_MS 30000

// --- the remote -----------------------------------------------------------------

typedef struct HostRemote {
    Str host; // lower case, without a port
    Str owner, repo;
} HostRemote;

typedef enum HostRemoteForm {
    HOST_REMOTE_HTTPS, // https://host/owner/repo.git
    HOST_REMOTE_SCP,   // git@host:owner/repo.git
    HOST_REMOTE_SSH,   // ssh://git@host/owner/repo.git
} HostRemoteForm;

// The host, owner and repository of a git remote URL, as `git remote get-url` prints it
// (surrounding white space is dropped). Understood: http(s)://[user@]host[:port]/owner/repo,
// [user@]host:owner/repo and ssh://[user@]host[:port]/owner/repo, each with or without ".git"
// and a final "/". Anything else is refused: another scheme, a password, more or fewer than two
// path parts, a query, characters a host or a name cannot hold.
bool hosting_remote_parse(Arena *arena, Str url, HostRemote *out);
// The page that opens a pull request of `branch` into `base`:
// https://HOST/OWNER/REPO/compare/BASE...BRANCH?expand=1, the names escaped for a URL.
Str hosting_compare_url(Arena *arena, const HostRemote *remote, Str base, Str branch);
// The URL of a remote in one of the forms above; what hosting_remote_parse reads back.
Str hosting_remote_url(Arena *arena, const HostRemote *remote, HostRemoteForm form);
// Where the API of a host answers when the settings name none: the public service's address for
// its own host, "https://HOST/api/v3" for an installation of one's own.
Str hosting_api_base(Arena *arena, Str host);

// --- the token --------------------------------------------------------------------

typedef struct HostTokenSource {
    // Reads an environment variable; NULL: getenv. Returns NULL when it is not set.
    const char *(*env)(void *user, const char *name);
    void *user;
    // After the environment, ask the service's command-line program (`gh auth token`). It runs a
    // child process and blocks up to five seconds. Tests leave it false.
    bool use_cli;
    const char *cli; // the program; NULL: "gh"
    Str host;        // passed to the program when it is not the public service's host
} HostTokenSource;

// The token: GH_TOKEN, then GITHUB_TOKEN, then the program's answer. False with *error when
// there is none or it does not look like one (empty, white space inside, over HOST_MAX_TOKEN).
// The error never holds what was read.
bool hosting_token(Arena *arena, const HostTokenSource *src, Str *token, Str *error);
// Whether a token may be sent to this URL: https anywhere, plain http only to 127.0.0.1 and
// localhost (the tests).
bool hosting_token_allowed(Str url);

// --- the client -------------------------------------------------------------------

typedef struct HostClient {
    Str api_base; // "https://api.example.com", no final "/"; see hosting_api_base
    Str token;    // may be empty: what anyone may read
    Str owner, repo;
    u32 timeout_ms; // of one exchange; 0: HOST_DEFAULT_TIMEOUT_MS
    u32 page;       // items per page; 0: HOST_PAGE (the tests ask for small pages)
} HostClient;

typedef struct HostRequest {
    const char *method; // "GET", "POST"
    Str url;
    Str body;  // JSON, or empty
    bool text; // the answer is text, perhaps behind one redirect (a log), not JSON
} HostRequest;

typedef struct HostResponse {
    int status;
    Str body;
    bool truncated; // text only: the beginning was dropped to keep HOST_MAX_LOG bytes
} HostResponse;

// One exchange: sends the request with the client's token and waits for the whole answer,
// whatever its status. A text request follows one redirect, without the token (the address it
// is sent to is signed). False with *error when the token may not go to that URL, the request
// cannot be made, nothing arrives in time or the answer is over its bound.
bool hosting_send(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
                  Str *error);
// What to tell the person about an answer that is not a success: "404: Not Found" with the
// service's own message, "status 404" when it sent none. Bounded, one line, and withheld
// altogether when the other side sent the token back in it.
Str hosting_error_message(Arena *arena, int status, Str body, Str token);

// Seconds since 1970 of a time as the service writes it ("2026-01-31T12:00:00Z", with or
// without fractions, with "Z" or an offset). False for anything else.
bool hosting_time_parse(Str text, i64 *out);

// --- the signed-in user -------------------------------------------------------------

bool hosting_req_user(Arena *arena, const HostClient *c, HostRequest *out);
bool hosting_parse_user(Arena *arena, Str json, Str *login, Str *error);
bool hosting_fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error);

// --- pull requests --------------------------------------------------------------------

typedef struct HostPull {
    u32 number;
    Str title, author;
    Str head_ref, head_sha, base_ref;
    Str node_id; // what the viewed marks are set with
    Str url;     // its page, for a browser; http(s) or empty
    Str body;    // empty in a list
    bool draft;
    i64 updated;    // seconds since 1970; 0 when the service did not say
    Str *reviewers; // logins a review was requested from
    u32 reviewer_count;
} HostPull;

typedef enum HostPullKind {
    HOST_PULL_OTHER,
    HOST_PULL_MINE,      // written by the person
    HOST_PULL_TO_REVIEW, // a review was requested from the person
} HostPullKind;

// Logins are compared without regard to case. An empty login gives HOST_PULL_OTHER.
HostPullKind hosting_pull_kind(const HostPull *pull, Str login);

// Open pull requests, the most recently updated first. `page` counts from 1.
bool hosting_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out);
// Items that are not pull requests (no number, no head) are skipped; an answer that is not a
// list fails. At most HOST_MAX_PULLS.
bool hosting_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error);
bool hosting_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out);
bool hosting_parse_pull(Arena *arena, Str json, HostPull *out, Str *error);
// Every page, up to HOST_MAX_PULLS.
bool hosting_fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count, Str *error);
bool hosting_fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error);

// --- checks -----------------------------------------------------------------------------

typedef enum HostCheckState {
    HOST_CHECK_PENDING, // queued or running
    HOST_CHECK_PASSED,
    HOST_CHECK_FAILED,  // failed, timed out, cancelled, or waiting for someone
    HOST_CHECK_SKIPPED, // skipped, neutral or stale: neither passed nor failed
} HostCheckState;

typedef struct HostCheck {
    u64 id; // also the job's id when has_log
    Str name;
    Str status, conclusion; // as the service names them; conclusion is empty while pending
    HostCheckState state;
    i64 started, completed; // seconds since 1970; 0: not yet
    Str url;                // its page; http(s) or empty
    bool has_log;           // a job whose log hosting_fetch_job_log can ask for
} HostCheck;

typedef struct HostCheckSummary {
    u32 passed, failed, pending, skipped;
} HostCheckSummary;

HostCheckState hosting_check_state(Str status, Str conclusion);
HostCheckSummary hosting_check_summary(const HostCheck *checks, u32 count);
// "5 passed, 1 failed, 2 pending"; counts that are zero are left out, and no checks at all is
// "no checks".
Str hosting_check_summary_text(Arena *arena, HostCheckSummary s);

// The checks of a commit; `sha` is 7 to 64 hexadecimal digits. `page` counts from 1.
bool hosting_req_checks(Arena *arena, const HostClient *c, Str sha, u32 page, HostRequest *out);
// *total is how many the service says there are in all.
bool hosting_parse_checks(Arena *arena, Str json, HostCheck **out, u32 *count, u32 *total,
                          Str *error);
// Every page, up to HOST_MAX_CHECKS.
bool hosting_fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                          Str *error);

bool hosting_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
bool hosting_req_job_rerun(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
// The log of a job, as the service keeps it (each line starts with a time; colours are escape
// sequences). Of a log over HOST_MAX_LOG the end is kept, from the start of a line, and
// *truncated (may be NULL) says so. Bytes that are not UTF-8 are left as they are.
bool hosting_fetch_job_log(Arena *arena, const HostClient *c, u64 job, Str *log, bool *truncated,
                           Str *error);
bool hosting_rerun_job(Arena *arena, const HostClient *c, u64 job, Str *error);

// A log as a person reads it: the time each line starts with is dropped, and so are escape
// sequences (colours, titles), carriage returns and the other control characters but tabs. The
// markers of a group ("##[group]name", "##[endgroup]") become the name alone and nothing, and
// those of an annotation ("##[error]", "##[warning]", "##[notice]") a word ("Error: "). Never
// longer than the log.
Str hosting_log_clean(Arena *arena, Str log);

// --- references to files in a log --------------------------------------------------------

typedef struct HostLogRef {
    usize start, end; // bytes of the log: the path, the line and the column
    Str path;         // inside the log, without a leading "./"
    u32 line, col;    // from 1; col is 0 when there is none
} HostLogRef;

// Finds "path:line" and "path:line:col" in text, in order and without overlap, at most
// HOST_MAX_LOG_REFS. A path has a "/" or a name with an extension that starts with a letter,
// and holds a letter; so times ("12:34:56"), versions ("1.2.3:4"), "localhost:8080" and
// anything inside a URL are not references. A name such as "example.com:443" still looks like
// one, and a path may be absolute or climb with "..": whoever opens a reference checks that
// the file is one of the project.
u32 hosting_log_refs(Arena *arena, Str text, HostLogRef **out);

// --- review comments -----------------------------------------------------------------------

typedef enum HostSide {
    HOST_SIDE_RIGHT, // the new text
    HOST_SIDE_LEFT,  // the text that was there
} HostSide;

typedef struct HostComment {
    u64 id;
    u64 in_reply_to; // 0: it starts a thread
    Str path;
    u32 line;       // of the side; 0 when the change it was made on is gone (outdated)
    u32 start_line; // of a comment on several lines, else 0
    HostSide side;
    Str body, author;
    i64 created; // seconds since 1970, or 0
    Str commit_id;
    Str url; // its page; http(s) or empty
} HostComment;

typedef struct HostThread {
    HostComment **comments; // the first one started it; the rest in the order received
    u32 count;
    Str node_id; // what resolving it needs; empty until hosting_threads_apply
    bool resolved;
} HostThread;

// What the service knows of a thread beyond its comments.
typedef struct HostThreadState {
    Str node_id;
    u64 first_comment; // the id of the comment that started it
    bool resolved;
} HostThreadState;

// The review comments of a pull request, oldest first. `page` counts from 1.
bool hosting_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page,
                          HostRequest *out);
// Items without an id or a path are skipped. At most HOST_MAX_COMMENTS.
bool hosting_parse_comments(Arena *arena, Str json, HostComment **out, u32 *count, Str *error);
bool hosting_parse_comment(Arena *arena, Str json, HostComment *out, Str *error);
// Groups comments into threads, in the order their first comments came. A reply to a comment
// that did not come before it starts a thread of its own, so no chain of replies goes round.
u32 hosting_threads(Arena *arena, HostComment *comments, u32 count, HostThread **out);
// The threads' states, a page at a time: `cursor` is empty for the first, then *next of the
// answer before, which is empty after the last.
bool hosting_req_thread_states(Arena *arena, const HostClient *c, u32 number, Str cursor,
                               HostRequest *out);
bool hosting_parse_thread_states(Arena *arena, Str json, HostThreadState **out, u32 *count,
                                 Str *next, Str *error);
// Gives each thread the node id and resolved state of the one that starts with the same comment.
void hosting_threads_apply(HostThread *threads, u32 count, const HostThreadState *states,
                           u32 state_count);
// Comments (every page, up to HOST_MAX_COMMENTS) grouped into threads, with their states.
bool hosting_fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                           u32 *count, Str *error);

// Resolves a thread, or with resolved false opens it again.
bool hosting_req_thread_resolve(Arena *arena, const HostClient *c, Str thread_node_id,
                                bool resolved, HostRequest *out);
// The answer to a change: fails with the service's message when it refused.
bool hosting_parse_done(Arena *arena, Str json, Str *error);
bool hosting_resolve_thread(Arena *arena, const HostClient *c, Str thread_node_id, bool resolved,
                            Str *error);

// --- viewed files ------------------------------------------------------------------------------

typedef enum HostViewed {
    HOST_UNVIEWED,
    HOST_VIEWED,
    HOST_VIEWED_DISMISSED, // viewed, then the file changed
} HostViewed;

typedef struct HostFileView {
    Str path;
    HostViewed state;
} HostFileView;

// The files of a pull request with the person's viewed state, a page at a time (cursor and
// *next as for the thread states). *pull_node_id is the pull request's.
bool hosting_req_viewed(Arena *arena, const HostClient *c, u32 number, Str cursor,
                        HostRequest *out);
bool hosting_parse_viewed(Arena *arena, Str json, HostFileView **out, u32 *count, Str *pull_node_id,
                          Str *next, Str *error);
// Every page, up to HOST_MAX_FILES.
bool hosting_fetch_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out,
                          u32 *count, Str *pull_node_id, Str *error);
// Marks a file as viewed, or with viewed false takes the mark away. pull_node_id is
// HostPull.node_id.
bool hosting_req_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path,
                            bool viewed, HostRequest *out);
bool hosting_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path, bool viewed,
                        Str *error);

// --- the conversation --------------------------------------------------------------------------

// A comment on the pull request itself, on no line: what its Conversation shows.
typedef struct HostNote {
    u64 id;
    Str body, author;
    i64 created; // seconds since 1970, or 0
    Str url;     // its page; http(s) or empty
} HostNote;

// The comments of a pull request, the oldest first. `page` counts from 1.
bool hosting_req_notes(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out);
// Items with no id are skipped; an answer that is not a list fails. At most HOST_MAX_COMMENTS.
bool hosting_parse_notes(Arena *arena, Str json, HostNote **out, u32 *count, Str *error);
bool hosting_parse_note(Arena *arena, Str json, HostNote *out, Str *error);
// Every page, up to HOST_MAX_COMMENTS.
bool hosting_fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                         Str *error);
// A new comment. False for an empty body or one over HOST_MAX_TEXT.
bool hosting_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out);
// *out is the comment as the service stored it.
bool hosting_post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                       Str *error);

// --- reviews -----------------------------------------------------------------------------------

typedef enum HostReviewEvent {
    HOST_REVIEW_COMMENT,
    HOST_REVIEW_APPROVE,
    HOST_REVIEW_REQUEST_CHANGES,
} HostReviewEvent;

typedef struct HostDraftComment {
    Str path, body;
    u32 line;       // from 1
    u32 start_line; // 0, or the first line of several, below `line`
    HostSide side;
} HostDraftComment;

typedef struct HostReview {
    Str commit_id; // the commit the lines are of: the pull request's head_sha
    Str body;
    HostReviewEvent event;
    const HostDraftComment *comments;
    u32 comment_count;
} HostReview;

// A review, submitted at once with its inline comments. False with *error (may be NULL) for
// one the service would refuse: no commit, a comment without a path, a body or a line, lines
// the wrong way round, more than HOST_MAX_DRAFTS comments, or nothing to say when it is not
// an approval.
bool hosting_req_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                        HostRequest *out, Str *error);
// *id is the review's.
bool hosting_parse_review(Arena *arena, Str json, u64 *id, Str *error);
bool hosting_submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                           u64 *id, Str *error);
// A reply to a review comment; `comment` is the id of the comment that started the thread.
bool hosting_req_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
                       HostRequest *out);
// *out is the comment as the service stored it.
bool hosting_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
                   HostComment *out, Str *error);

#endif
