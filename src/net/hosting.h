// net/hosting: the service a repository is hosted on: its pull requests (merge requests, on
// GitLab), their checks, the review comments and the "viewed" marks. Headless. Three services
// are known: GitHub (hosting_github.c), GitLab (hosting_gitlab.c) and Bitbucket Cloud
// (hosting_bitbucket.c); nothing here names one but in the table of what each can do.
//
// Three layers:
//   pure      hosting_remote_parse, hosting_log_refs, hosting_threads, the summaries: no I/O
//   requests  each service's requests and the readers of their answers, in hosting_wire.h: no
//             I/O either, so both are tested and fuzzed without a network
//   blocking  hosting_fetch_* and the other verbs do the exchanges of one question with the
//             client's service and return when it is answered. They block: call them from the
//             thread pool, with an arena of that job.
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

// --- the services -----------------------------------------------------------------

typedef enum HostProvider {
    HOST_GITHUB,    // github.com, and GitHub Enterprise Server
    HOST_GITLAB,    // gitlab.com, and an installation of one's own
    HOST_BITBUCKET, // bitbucket.org alone: Bitbucket Data Center has another API
    HOST_PROVIDER_COUNT,
} HostProvider;

// What a service is called and what it can do, for the editor to offer only that.
typedef struct HostService {
    const char *name; // "GitHub"
    const char *pull; // what it calls a pull request: "pull request", "merge request"
    const char *cli;  // its command-line program that keeps a token, or NULL
    const char *env;  // where a token is read from, as a person is told: "GH_TOKEN"
    bool viewed;      // it keeps each person's "viewed" mark of each file
    bool rerun;       // a check can be run again on its own
} HostService;

const HostService *hosting_service(HostProvider provider);
// The service of a host: github.com, gitlab.com and bitbucket.org (any case) are theirs; any
// other host is `other`'s.
HostProvider hosting_provider(Str host, HostProvider other);

// --- the remote -----------------------------------------------------------------

typedef struct HostRemote {
    Str host;  // lower case, without a port
    Str owner; // GitLab's groups nest: "group/subgroup", on a host that is not GitHub's or
               // Bitbucket's own
    Str repo;
    HostProvider provider; // hosting_provider(host, HOST_GITHUB)
} HostRemote;

typedef enum HostRemoteForm {
    HOST_REMOTE_HTTPS, // https://host/owner/repo.git
    HOST_REMOTE_SCP,   // git@host:owner/repo.git
    HOST_REMOTE_SSH,   // ssh://git@host/owner/repo.git
} HostRemoteForm;

#define HOST_MAX_GROUPS 20 // parts of an owner, as GitLab nests groups

// The host, owner and repository of a git remote URL, as `git remote get-url` prints it
// (surrounding white space is dropped). Understood: http(s)://[user@]host[:port]/owner/repo,
// [user@]host:owner/repo and ssh://[user@]host[:port]/owner/repo, each with or without ".git"
// and a final "/". The owner is one path part on github.com and bitbucket.org, and up to
// HOST_MAX_GROUPS elsewhere. Anything else is refused: another scheme, a password, a query,
// characters a host or a name cannot hold.
bool hosting_remote_parse(Arena *arena, Str url, HostRemote *out);
// The page that opens a pull request of `branch` into `base`, on the remote's service, the
// names escaped for a URL. GitHub: https://HOST/OWNER/REPO/compare/BASE...BRANCH?expand=1.
Str hosting_compare_url(Arena *arena, const HostRemote *remote, Str base, Str branch);
// The URL of a remote in one of the forms above; what hosting_remote_parse reads back.
Str hosting_remote_url(Arena *arena, const HostRemote *remote, HostRemoteForm form);
// Where the API of a service answers on a host when the settings name none: the public
// service's address for its own host, else "https://HOST/api/v3" (GitHub) or
// "https://HOST/api/v4" (GitLab). Bitbucket answers on bitbucket.org alone: empty elsewhere.
Str hosting_api_base(Arena *arena, HostProvider provider, Str host);

// --- the token --------------------------------------------------------------------

typedef struct HostTokenSource {
    HostProvider provider;
    // Reads an environment variable; NULL: getenv. Returns NULL when it is not set.
    const char *(*env)(void *user, const char *name);
    void *user;
    // After the environment, ask the service's command-line program (`gh auth token`, `glab auth
    // status --show-token`). It runs a child process and blocks up to five seconds. Tests leave it
    // false.
    bool use_cli;
    const char *cli; // the program; NULL: the service's (HostService.cli)
    Str host;        // passed to the program when it is not the public service's host
} HostTokenSource;

// The token of the source's service. GitHub: GH_TOKEN, then GITHUB_TOKEN, then `gh auth token`.
// GitLab: GITLAB_TOKEN, then the token `glab auth status --show-token` prints. Bitbucket:
// BITBUCKET_TOKEN (an API token or an access token; both go as a bearer token). False with
// *error when there is none or it does not look like one (empty, white space inside, over
// HOST_MAX_TOKEN). The error never holds what was read.
bool hosting_token(Arena *arena, const HostTokenSource *src, Str *token, Str *error);
// Whether a token may be sent to this URL: to the scheme, host and port of the API it was made
// for, and only over https, or plain http to 127.0.0.1 and localhost (the tests).
bool hosting_token_allowed(Str url, Str api_base);

// --- the client -------------------------------------------------------------------

typedef struct HostClient {
    HostProvider provider;
    Str api_base; // "https://api.example.com", no final "/"; see hosting_api_base
    Str token;    // may be empty: what anyone may read
    Str owner, repo;
    u32 timeout_ms; // of one exchange; 0: HOST_DEFAULT_TIMEOUT_MS
    u32 page;       // items per page; 0: the service's largest, at most HOST_PAGE (the tests
                    // ask for small pages)
} HostClient;

typedef struct HostRequest {
    const char *method; // "GET", "POST", "PUT", "DELETE"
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

bool hosting_fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error);

// --- pull requests --------------------------------------------------------------------

typedef struct HostPull {
    u32 number;
    Str title, author;
    Str head_ref, head_sha, base_ref;
    Str node_id; // what the viewed marks are set with; empty where the service keeps none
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

// Open pull requests, the most recently updated first, up to HOST_MAX_PULLS.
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
    u64 id; // the service's, or 0 where it names checks otherwise
    Str name;
    Str status, conclusion; // as the service names them; conclusion is empty while pending
    HostCheckState state;
    i64 started, completed; // seconds since 1970; 0: not yet
    Str url;                // its page; http(s) or empty
    Str job; // what hosting_fetch_job_log and hosting_rerun_job take; empty: it has no log
} HostCheck;

typedef struct HostCheckSummary {
    u32 passed, failed, pending, skipped;
} HostCheckSummary;

// GitHub's names: status "completed" and a conclusion; the other services map theirs to these.
HostCheckState hosting_check_state(Str status, Str conclusion);
HostCheckSummary hosting_check_summary(const HostCheck *checks, u32 count);
// "5 passed, 1 failed, 2 pending"; counts that are zero are left out, and no checks at all is
// "no checks".
Str hosting_check_summary_text(Arena *arena, HostCheckSummary s);

// The checks of a commit (`sha` is 7 to 64 hexadecimal digits): GitHub's check runs, the jobs
// of GitLab's latest pipeline of the commit, Bitbucket's build statuses with the steps of its
// Pipelines. Up to HOST_MAX_CHECKS.
bool hosting_fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                          Str *error);
// The log of a job, as the service keeps it (lines may start with a time; colours are escape
// sequences). Of a log over HOST_MAX_LOG the end is kept, from the start of a line, and
// *truncated (may be NULL) says so. Bytes that are not UTF-8 are left as they are.
bool hosting_fetch_job_log(Arena *arena, const HostClient *c, Str job, Str *log, bool *truncated,
                           Str *error);
// Fails at once where the service cannot run one job again (HostService.rerun).
bool hosting_rerun_job(Arena *arena, const HostClient *c, Str job, Str *error);

// A log as a person reads it: the time each line starts with is dropped, and so are escape
// sequences (colours, titles), carriage returns and the other control characters but tabs. The
// markers of a group ("##[group]name", "##[endgroup]") become the name alone and nothing,
// those of an annotation ("##[error]", "##[warning]", "##[notice]") a word ("Error: "), and
// GitLab's section markers ("section_start:TIME:NAME", up to the carriage return) nothing.
// Never longer than the log.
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
    Str node_id; // what replying and resolving name it by, where the service needs more than
                 // its first comment; empty until hosting_threads_apply
    bool resolved;
} HostThread;

// What the service knows of a thread beyond its comments.
typedef struct HostThreadState {
    Str node_id;
    u64 first_comment; // the id of the comment that started it
    bool resolved;
} HostThreadState;

// Groups comments into threads, in the order their first comments came. A reply to a comment
// that did not come before it starts a thread of its own, so no chain of replies goes round.
u32 hosting_threads(Arena *arena, HostComment *comments, u32 count, HostThread **out);
// Gives each thread the node id and resolved state of the one that starts with the same comment.
void hosting_threads_apply(HostThread *threads, u32 count, const HostThreadState *states,
                           u32 state_count);
// The review comments of a pull request, the comments on lines, up to HOST_MAX_COMMENTS,
// grouped into threads with their states.
bool hosting_fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                           u32 *count, Str *error);
// Resolves a thread, or with resolved false opens it again; `thread_node_id` is its node_id.
bool hosting_resolve_thread(Arena *arena, const HostClient *c, u32 number, Str thread_node_id,
                            bool resolved, Str *error);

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

// The files of a pull request with the person's viewed state, up to HOST_MAX_FILES.
// *pull_node_id is the pull request's. Fails at once where the service keeps no such marks
// (HostService.viewed).
bool hosting_fetch_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out,
                          u32 *count, Str *pull_node_id, Str *error);
// Marks a file as viewed, or with viewed false takes the mark away. pull_node_id is
// HostPull.node_id.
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

// The comments of a pull request on no line, the oldest first, up to HOST_MAX_COMMENTS.
bool hosting_fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                         Str *error);
// A new comment. False for an empty body or one over HOST_MAX_TEXT. *out is the comment as the
// service stored it.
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

// Whether the service would refuse a review: no commit, a comment without a path, a body or a
// line, lines the wrong way round, more than HOST_MAX_DRAFTS comments, nothing to say when it
// is not an approval. NULL when it is fine.
const char *hosting_review_problem(const HostReview *review);
// A review with its inline comments: on GitHub one review; on GitLab draft notes published at
// once, then the approval; on Bitbucket one comment after the other, then the verdict (on a
// failure, those already made are deleted again). *id is the review's, or 0 where the service
// keeps no review as one.
bool hosting_submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                           u64 *id, Str *error);
// A reply in a thread: `comment` is the id of the comment that started it, `thread_node_id`
// the thread's node_id. *out is the comment as the service stored it.
bool hosting_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str thread_node_id,
                   Str body, HostComment *out, Str *error);

#endif
