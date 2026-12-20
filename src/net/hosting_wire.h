// net/hosting_wire: what the services of net/hosting.h say on the wire. For hosting*.c, their
// tests and their fuzz target; the editor uses net/hosting.h alone.
//
// Each service has requests (`*_req_*`, which fill a HostRequest and fail for a question that
// cannot be asked) and readers of the answers (`*_parse_*`); neither does I/O. hosting.c holds
// what they share (the `host_*` helpers) and sends each verb of net/hosting.h to the client's
// service through its HostVerbs.
#ifndef WYE_NET_HOSTING_WIRE_H
#define WYE_NET_HOSTING_WIRE_H

#include "base/json.h"
#include "net/hosting.h"

// --- shared by the services --------------------------------------------------------

bool host_fail(Arena *arena, Str *error, const char *fmt, ...) WYE_PRINTF(3, 4);
bool host_eq_nocase(Str a, Str b);
// An owner, a repository or a user name: what goes into a URL's path unescaped.
bool host_name_ok(Str s);
bool host_sha_ok(Str sha); // 7 to 64 hexadecimal digits
// Every byte that is not a letter, a digit or one of -._~ escaped, and "/" too unless kept.
Str host_escape(Arena *arena, Str s, bool keep_slash);

// Fields of an answer: bounded copies in the arena; a one-line name has control characters
// turned into spaces; a URL is http(s) without blanks, else empty.
Str host_bounded(Arena *arena, Str s, usize max);
Str host_text_field(Arena *arena, const JsonValue *v, const char *key);
Str host_name_of(Arena *arena, const JsonValue *v);
Str host_name_field(Arena *arena, const JsonValue *v, const char *key);
Str host_url_field(Arena *arena, const JsonValue *v, const char *key);
// A positive whole number no larger than max, else 0.
u64 host_whole(const JsonValue *v, f64 max);
u64 host_id_field(const JsonValue *v, const char *key);
u32 host_line_field(const JsonValue *v, const char *key);
i64 host_time_field(const JsonValue *v, const char *key);
// The answer as JSON of the type asked for, in `scratch`, or NULL with *error in `arena`.
JsonValue *host_parse_json(Arena *scratch, Arena *arena, Str json, JsonType type, Str *error);
// One bounded line out of a message of the other side, without the token.
Str host_message_text(Arena *arena, Str message, Str token);
// A JSON object of string fields, as a request's body: {"k0":"v0",...}.
Str host_json_strings(Arena *arena, const char *const *keys, const Str *values, u32 count);

// Whether the client can be asked at all: an API address, and an owner and a repository that
// are names (the owner may hold "/" when groups may nest).
bool host_client_ok(const HostClient *c, bool groups);
// Items per page: the client's, at most `max`.
u32 host_page_size(const HostClient *c, u32 max);
// An exchange whose answer must be a success; the service's message otherwise.
bool host_ask(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
              Str *error);
bool host_bad_request(Arena *arena, Str *error);
// A job named by a decimal number, as GitHub and GitLab name theirs; 0 for anything else.
u64 host_job_number(Str job);
// A copy of `n` items of `size` bytes in the arena (one item's room for none).
void *host_copy(Arena *arena, const void *items, usize n, usize size);

// The verbs of net/hosting.h, as each service does them.
typedef struct HostVerbs {
    bool (*fetch_user)(Arena *, const HostClient *, Str *, Str *);
    bool (*fetch_pulls)(Arena *, const HostClient *, HostPull **, u32 *, Str *);
    bool (*fetch_pull)(Arena *, const HostClient *, u32, HostPull *, Str *);
    bool (*fetch_checks)(Arena *, const HostClient *, Str, HostCheck **, u32 *, Str *);
    bool (*fetch_job_log)(Arena *, const HostClient *, Str, Str *, bool *, Str *);
    bool (*rerun_job)(Arena *, const HostClient *, Str, Str *);
    bool (*fetch_threads)(Arena *, const HostClient *, u32, HostThread **, u32 *, Str *);
    bool (*resolve_thread)(Arena *, const HostClient *, u32, Str, bool, Str *);
    bool (*fetch_viewed)(Arena *, const HostClient *, u32, HostFileView **, u32 *, Str *, Str *);
    bool (*set_viewed)(Arena *, const HostClient *, Str, Str, bool, Str *);
    bool (*fetch_notes)(Arena *, const HostClient *, u32, HostNote **, u32 *, Str *);
    bool (*post_note)(Arena *, const HostClient *, u32, Str, HostNote *, Str *);
    bool (*submit_review)(Arena *, const HostClient *, u32, const HostReview *, u64 *, Str *);
    bool (*reply)(Arena *, const HostClient *, u32, u64, Str, Str, HostComment *, Str *);
} HostVerbs;

extern const HostVerbs k_github_verbs, k_gitlab_verbs, k_bitbucket_verbs;

// --- GitHub: REST, and GraphQL for resolved threads and viewed files ---------------

// The page `page` (from 1) of a list, or the object asked for.
bool github_req_user(Arena *arena, const HostClient *c, HostRequest *out);
bool github_parse_user(Arena *arena, Str json, Str *login, Str *error);
bool github_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out);
// Items that are not pull requests (no number, no head) are skipped; an answer that is not a
// list fails. At most HOST_MAX_PULLS.
bool github_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error);
bool github_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out);
bool github_parse_pull(Arena *arena, Str json, HostPull *out, Str *error);
bool github_req_checks(Arena *arena, const HostClient *c, Str sha, u32 page, HostRequest *out);
// *total is how many the service says there are in all.
bool github_parse_checks(Arena *arena, Str json, HostCheck **out, u32 *count, u32 *total,
                         Str *error);
bool github_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
bool github_req_job_rerun(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
bool github_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out);
// Items without an id or a path are skipped. At most HOST_MAX_COMMENTS.
bool github_parse_comments(Arena *arena, Str json, HostComment **out, u32 *count, Str *error);
bool github_parse_comment(Arena *arena, Str json, HostComment *out, Str *error);
// The threads' states, a page at a time: `cursor` is empty for the first, then *next of the
// answer before, which is empty after the last.
bool github_req_thread_states(Arena *arena, const HostClient *c, u32 number, Str cursor,
                              HostRequest *out);
bool github_parse_thread_states(Arena *arena, Str json, HostThreadState **out, u32 *count,
                                Str *next, Str *error);
bool github_req_thread_resolve(Arena *arena, const HostClient *c, Str thread_node_id, bool resolved,
                               HostRequest *out);
// The answer to a change asked through GraphQL: fails with the service's message when it
// refused.
bool github_parse_done(Arena *arena, Str json, Str *error);
bool github_req_viewed(Arena *arena, const HostClient *c, u32 number, Str cursor, HostRequest *out);
bool github_parse_viewed(Arena *arena, Str json, HostFileView **out, u32 *count, Str *pull_node_id,
                         Str *next, Str *error);
bool github_req_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path,
                           bool viewed, HostRequest *out);
bool github_req_notes(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out);
// Items with no id are skipped; an answer that is not a list fails. At most HOST_MAX_COMMENTS.
bool github_parse_notes(Arena *arena, Str json, HostNote **out, u32 *count, Str *error);
bool github_parse_note(Arena *arena, Str json, HostNote *out, Str *error);
bool github_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out);
// False with *error (may be NULL) for what hosting_review_problem refuses.
bool github_req_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                       HostRequest *out, Str *error);
bool github_parse_review(Arena *arena, Str json, u64 *id, Str *error);
bool github_req_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
                      HostRequest *out);

// --- GitLab: REST v4 ---------------------------------------------------------------
//
// The project is named by its path, escaped ("group%2Fsub%2Frepo"); a merge request by its
// iid, the number people see. Threads and the conversation are the merge request's
// discussions; the checks are the jobs of the latest pipeline of a commit.

// The diff refs of a merge request, which a comment's position names.
typedef struct GitlabRefs {
    Str base_sha, start_sha, head_sha;
} GitlabRefs;

// One note of a discussion, with what the discussion says of it.
typedef struct GitlabDiscussion {
    Str id;          // the discussion's
    bool resolvable; // a thread on lines that can be resolved
    bool resolved;
    HostComment *notes; // the first started it; path empty for one on no line
    u32 count;
} GitlabDiscussion;

bool gitlab_req_user(Arena *arena, const HostClient *c, HostRequest *out);
// The login is the user's "username".
bool gitlab_parse_user(Arena *arena, Str json, Str *login, Str *error);
bool gitlab_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out);
bool gitlab_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error);
bool gitlab_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out);
// *refs (may be NULL) are its diff refs, empty when the service gave none.
bool gitlab_parse_pull(Arena *arena, Str json, HostPull *out, GitlabRefs *refs, Str *error);
// The latest pipeline of a commit, then its jobs a page at a time.
bool gitlab_req_pipelines(Arena *arena, const HostClient *c, Str sha, HostRequest *out);
// *id is 0 when the commit has no pipeline.
bool gitlab_parse_pipelines(Arena *arena, Str json, u64 *id, Str *error);
bool gitlab_req_jobs(Arena *arena, const HostClient *c, u64 pipeline, u32 page, HostRequest *out);
bool gitlab_parse_jobs(Arena *arena, Str json, HostCheck **out, u32 *count, Str *error);
HostCheckState gitlab_job_state(Str status, bool allow_failure);
bool gitlab_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
bool gitlab_req_job_retry(Arena *arena, const HostClient *c, u64 job, HostRequest *out);
bool gitlab_req_discussions(Arena *arena, const HostClient *c, u32 number, u32 page,
                            HostRequest *out);
// System notes (the service's own "added 1 commit") are left out: a discussion may be left
// with none (count 0), and still counts in the page. A note whose position is of another head than
// `head_sha` (when not empty) is outdated: its line is 0. At most HOST_MAX_COMMENTS notes.
bool gitlab_parse_discussions(Arena *arena, Str json, Str head_sha, GitlabDiscussion **out,
                              u32 *count, Str *error);
bool gitlab_req_resolve(Arena *arena, const HostClient *c, u32 number, Str discussion,
                        bool resolved, HostRequest *out);
bool gitlab_req_reply(Arena *arena, const HostClient *c, u32 number, Str discussion, Str body,
                      HostRequest *out);
// A note of a discussion, as made: the answer to a reply or to a new note.
bool gitlab_parse_note(Arena *arena, Str json, HostComment *out, Str *error);
bool gitlab_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out);
bool gitlab_req_diffs(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out);

// A line of a file's diff as GitLab positions a comment: the line on each side (0 for none)
// and its line code, "SHA1(path)_OLD_NEW".
typedef struct GitlabLine {
    u32 old_line, new_line;
    bool added, removed;
} GitlabLine;

// The diff of one file of a merge request.
typedef struct GitlabFileDiff {
    Str old_path, new_path, diff;
} GitlabFileDiff;

bool gitlab_parse_diffs(Arena *arena, Str json, GitlabFileDiff **out, u32 *count, Str *error);
// Finds the line `line` of a side in a unified diff (hunks only); a line outside the hunks is
// an unchanged one, both of its numbers counted from the nearest hunk. False when the line is
// on the side's removed (new side) or added (old side) text that the hunks do not hold.
bool gitlab_diff_line(Str diff, HostSide side, u32 line, GitlabLine *out);
// "SHA1(path)_OLD_NEW", as GitLab names a line of a diff.
Str gitlab_line_code(Arena *arena, Str path, const GitlabLine *line);
// A draft note on lines (draft->path set) or on none, positioned against the refs.
bool gitlab_req_draft(Arena *arena, const HostClient *c, u32 number, const GitlabRefs *refs,
                      const HostDraftComment *draft, Str old_path, const GitlabLine *first,
                      const GitlabLine *last, HostRequest *out);
bool gitlab_parse_draft(Arena *arena, Str json, u64 *id, Str *error);
bool gitlab_req_draft_delete(Arena *arena, const HostClient *c, u32 number, u64 draft,
                             HostRequest *out);
// Publishes every draft note of the person; `event` says whether changes are asked for.
bool gitlab_req_publish(Arena *arena, const HostClient *c, u32 number, HostReviewEvent event,
                        HostRequest *out);
bool gitlab_req_approve(Arena *arena, const HostClient *c, u32 number, Str sha, HostRequest *out);

// --- Bitbucket Cloud: REST 2.0 -----------------------------------------------------
//
// The repository is WORKSPACE/SLUG; pages are asked with pagelen and page, and the last one
// has no "next". Users are named by their nickname. The checks are the commit's build statuses
// with the steps of its latest pipeline, whose logs can be read.

typedef struct BitbucketComment {
    HostComment c; // path empty for one on no line
    bool resolved; // the thread it starts was resolved
} BitbucketComment;

bool bitbucket_req_user(Arena *arena, const HostClient *c, HostRequest *out);
bool bitbucket_parse_user(Arena *arena, Str json, Str *login, Str *error);
bool bitbucket_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out);
// *more says there is a page after this one.
bool bitbucket_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, bool *more,
                           Str *error);
bool bitbucket_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out);
bool bitbucket_parse_pull(Arena *arena, Str json, HostPull *out, Str *error);
// The whole hash of a commit named by its first digits.
bool bitbucket_req_commit(Arena *arena, const HostClient *c, Str sha, HostRequest *out);
bool bitbucket_parse_commit(Arena *arena, Str json, Str *hash, Str *error);
bool bitbucket_req_statuses(Arena *arena, const HostClient *c, Str sha, u32 page, HostRequest *out);
// Statuses Bitbucket Pipelines made itself are left out: its steps stand for them.
bool bitbucket_parse_statuses(Arena *arena, Str json, HostCheck **out, u32 *count, bool *more,
                              Str *error);
bool bitbucket_req_pipelines(Arena *arena, const HostClient *c, Str sha, HostRequest *out);
// *uuid is empty when the commit has no pipeline.
bool bitbucket_parse_pipelines(Arena *arena, Str json, Str *uuid, Str *error);
bool bitbucket_req_steps(Arena *arena, const HostClient *c, Str pipeline, u32 page,
                         HostRequest *out);
// Each step's job is "PIPELINE STEP", the two uuids.
bool bitbucket_parse_steps(Arena *arena, Str json, Str pipeline, HostCheck **out, u32 *count,
                           bool *more, Str *error);
// `job` is a step's: "PIPELINE STEP".
bool bitbucket_req_step_log(Arena *arena, const HostClient *c, Str job, HostRequest *out);
bool bitbucket_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page,
                            HostRequest *out);
// Deleted comments are left out. At most HOST_MAX_COMMENTS.
bool bitbucket_parse_comments(Arena *arena, Str json, BitbucketComment **out, u32 *count,
                              bool *more, Str *error);
bool bitbucket_parse_comment(Arena *arena, Str json, BitbucketComment *out, Str *error);
// A new comment: on lines when `draft` names a path, in reply to `parent` when not 0.
bool bitbucket_req_comment(Arena *arena, const HostClient *c, u32 number, Str body,
                           const HostDraftComment *draft, u64 parent, HostRequest *out);
bool bitbucket_req_comment_delete(Arena *arena, const HostClient *c, u32 number, u64 comment,
                                  HostRequest *out);
bool bitbucket_req_resolve(Arena *arena, const HostClient *c, u32 number, u64 comment,
                           bool resolved, HostRequest *out);
// POST .../approve or .../request-changes.
bool bitbucket_req_verdict(Arena *arena, const HostClient *c, u32 number, HostReviewEvent event,
                           HostRequest *out);

#endif
