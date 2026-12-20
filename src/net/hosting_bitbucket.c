// Bitbucket Cloud, behind net/hosting.h: its REST API, 2.0, on bitbucket.org. Users are named
// by their nickname. The checks of a commit are its build statuses, with the steps of its
// latest pipeline in place of the statuses Bitbucket Pipelines made, so that their logs can be
// read. Bitbucket keeps no review as one: a review is its comments, then the verdict.
#include "net/hosting_wire.h"

#include "base/array.h"
#include "base/json.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PULL_PAGE 50 // the most pull requests Bitbucket lists at a time
#define MAX_UUID 64

typedef Array(HostCheck) CheckList;

// --- requests ---------------------------------------------------------------------------

static bool req_repo(Arena *arena, const HostClient *c, const char *method, HostRequest *out,
                     const char *fmt, ...) WYE_PRINTF(5, 6);
static bool req_repo(Arena *arena, const HostClient *c, const char *method, HostRequest *out,
                     const char *fmt, ...) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, false)) return false;
    char tail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tail, sizeof tail, fmt, ap);
    va_end(ap);
    out->method = method;
    out->url = str_fmt(arena, "%.*s/repositories/%.*s/%.*s/%s", STR_ARG(c->api_base),
                       STR_ARG(c->owner), STR_ARG(c->repo), tail);
    return true;
}

static u32 page_size(const HostClient *c) {
    return host_page_size(c, HOST_PAGE);
}

// The values of a page, and whether another follows; NULL when the answer is not a page.
static const JsonValue *page_values(Arena *scratch, Arena *arena, Str json, bool *more,
                                    Str *error) {
    *more = false;
    const JsonValue *v = host_parse_json(scratch, arena, json, JSON_OBJECT, error);
    const JsonValue *values = json_get(v, "values");
    if (v && (!values || values->type != JSON_ARRAY)) {
        host_fail(arena, error, "the answer is not a list");
        return NULL;
    }
    if (v) *more = json_str(json_get(v, "next"), S("")).len > 0;
    return values;
}

static Str user_of(Arena *arena, const JsonValue *account) {
    return host_name_field(arena, account, "nickname");
}

bool bitbucket_req_user(Arena *arena, const HostClient *c, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, false)) return false;
    out->method = "GET";
    out->url = str_fmt(arena, "%.*s/user", STR_ARG(c->api_base));
    return true;
}

bool bitbucket_parse_user(Arena *arena, Str json, Str *login, Str *error) {
    *login = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *login = user_of(arena, v);
    scratch_end(scratch);
    if (v && !login->len) return host_fail(arena, error, "the answer names no user");
    return v != NULL;
}

// --- pull requests ----------------------------------------------------------------------

static bool pull_from(Arena *arena, const JsonValue *v, HostPull *p) {
    *p = (HostPull){0};
    u64 number = host_whole(json_get(v, "id"), (f64)UINT32_MAX);
    const JsonValue *source = json_get(v, "source");
    if (!number) return false;
    p->number = (u32)number;
    p->head_ref = host_name_field(arena, json_get(source, "branch"), "name");
    p->head_sha = host_name_field(arena, json_get(source, "commit"), "hash");
    if (!p->head_ref.len || !p->head_sha.len) return false;
    p->title = host_name_field(arena, v, "title");
    p->author = user_of(arena, json_get(v, "author"));
    p->base_ref = host_name_field(arena, json_path(v, "destination.branch"), "name");
    p->url = host_url_field(arena, json_path(v, "links.html"), "href");
    p->body = host_text_field(arena, v, "description");
    p->draft = json_bool(json_get(v, "draft"), false);
    p->updated = host_time_field(v, "updated_on");
    // A list holds them only when asked for (bitbucket_req_pulls asks).
    const JsonValue *reviewers = json_get(v, "reviewers");
    u32 n = reviewers && reviewers->type == JSON_ARRAY ? reviewers->item_count : 0;
    n = MIN(n, (u32)HOST_MAX_REVIEWERS);
    p->reviewers = arena_alloc_n(
        arena, Str, n ? n : 1); // mutate: ignore (none allocated, never read, is as good as one)
    for (u32 i = 0; i < n; i++) {
        Str login = user_of(arena, reviewers->items[i]);
        if (login.len) p->reviewers[p->reviewer_count++] = login;
    }
    return true;
}

bool bitbucket_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out) {
    return req_repo(arena, c, "GET", out,
                    "pullrequests?state=OPEN&sort=-updated_on&fields=%%2Bvalues.reviewers"
                    "&pagelen=%u&page=%u",
                    host_page_size(c, PULL_PAGE), MAX(page, 1u));
}

bool bitbucket_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, bool *more,
                           Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *values = page_values(scratch.arena, arena, json, more, error);
    if (values) {
        u32 n = MIN(values->item_count, (u32)HOST_MAX_PULLS);
        *out = arena_alloc_n(arena, HostPull, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (pull_from(arena, values->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return values != NULL;
}

bool bitbucket_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out) {
    *out = (HostRequest){0};
    return number && req_repo(arena, c, "GET", out, "pullrequests/%u", number);
}

bool bitbucket_parse_pull(Arena *arena, Str json, HostPull *out, Str *error) {
    *out = (HostPull){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && pull_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostPull){0};
        return host_fail(arena, error, "the answer is not a pull request");
    }
    return ok;
}

// --- checks -------------------------------------------------------------------------------

bool bitbucket_req_statuses(Arena *arena, const HostClient *c, Str sha, u32 page,
                            HostRequest *out) {
    *out = (HostRequest){0};
    return host_sha_ok(sha) &&
           req_repo(arena, c, "GET", out, "commit/%.*s/statuses?pagelen=%u&page=%u", STR_ARG(sha),
                    page_size(c), MAX(page, 1u));
}

static HostCheckState status_state(Str state) {
    if (str_eq(state, S("SUCCESSFUL"))) return HOST_CHECK_PASSED;
    if (str_eq(state, S("INPROGRESS"))) return HOST_CHECK_PENDING;
    return HOST_CHECK_FAILED; // FAILED, STOPPED
}

bool bitbucket_parse_statuses(Arena *arena, Str json, HostCheck **out, u32 *count, bool *more,
                              Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *values = page_values(scratch.arena, arena, json, more, error);
    if (values) {
        u32 n = MIN(values->item_count, (u32)HOST_MAX_CHECKS);
        *out = arena_alloc_n(arena, HostCheck, n ? n : 1);
        for (u32 i = 0; i < n; i++) {
            const JsonValue *v = values->items[i];
            HostCheck k = {.name = host_name_field(arena, v, "name")};
            if (!k.name.len) k.name = host_name_field(arena, v, "key");
            k.url = host_url_field(arena, v, "url");
            if (!k.name.len || str_find(k.url, S("/pipelines/results/")) != STR_NPOS ||
                str_find(k.url, S("/addon/pipelines/")) != STR_NPOS)
                continue;
            k.status = host_name_field(arena, v, "state");
            k.state = status_state(k.status);
            if (k.state != HOST_CHECK_PENDING) k.conclusion = k.status;
            k.started = host_time_field(v, "created_on");
            if (k.state != HOST_CHECK_PENDING) k.completed = host_time_field(v, "updated_on");
            (*out)[(*count)++] = k;
        }
    }
    scratch_end(scratch);
    return values != NULL;
}

bool bitbucket_req_pipelines(Arena *arena, const HostClient *c, Str sha, HostRequest *out) {
    *out = (HostRequest){0};
    return host_sha_ok(sha) &&
           req_repo(arena, c, "GET", out,
                    "pipelines?target.commit.hash=%.*s&sort=-created_on&pagelen=1", STR_ARG(sha));
}

// A pipeline's or a step's uuid, "{...}": what goes, escaped, into a URL.
static bool uuid_ok(Str s) {
    if (s.len < 3 || s.len > MAX_UUID || s.ptr[0] != '{' || s.ptr[s.len - 1] != '}') return false;
    for (usize i = 1; i + 1 < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') ||
              c == '-'))
            return false;
    }
    return true;
}

bool bitbucket_parse_pipelines(Arena *arena, Str json, Str *uuid, Str *error) {
    *uuid = S("");
    bool more;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *values = page_values(scratch.arena, arena, json, &more, error);
    if (values) {
        Str u = json_str(json_get(json_at(values, 0), "uuid"), S(""));
        if (uuid_ok(u)) *uuid = str_dup(arena, u);
    }
    scratch_end(scratch);
    return values != NULL;
}

bool bitbucket_req_steps(Arena *arena, const HostClient *c, Str pipeline, u32 page,
                         HostRequest *out) {
    *out = (HostRequest){0};
    if (!uuid_ok(pipeline)) return false;
    ArenaMark scratch = scratch_begin(arena);
    bool ok =
        req_repo(arena, c, "GET", out, "pipelines/%.*s/steps?pagelen=%u&page=%u",
                 STR_ARG(host_escape(scratch.arena, pipeline, false)), page_size(c), MAX(page, 1u));
    scratch_end(scratch);
    return ok;
}

static HostCheckState step_state(Str state, Str result) {
    if (!str_eq(state, S("COMPLETED"))) return HOST_CHECK_PENDING; // PENDING, IN_PROGRESS
    if (str_eq(result, S("SUCCESSFUL"))) return HOST_CHECK_PASSED;
    if (str_eq(result, S("NOT_RUN")) || str_eq(result, S("SKIPPED"))) return HOST_CHECK_SKIPPED;
    return HOST_CHECK_FAILED; // FAILED, ERROR, STOPPED, EXPIRED
}

bool bitbucket_parse_steps(Arena *arena, Str json, Str pipeline, HostCheck **out, u32 *count,
                           bool *more, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *values = page_values(scratch.arena, arena, json, more, error);
    if (values) {
        u32 n = MIN(values->item_count, (u32)HOST_MAX_CHECKS);
        *out = arena_alloc_n(arena, HostCheck, n ? n : 1);
        for (u32 i = 0; i < n; i++) {
            const JsonValue *v = values->items[i];
            Str uuid = json_str(json_get(v, "uuid"), S(""));
            HostCheck k = {.name = host_name_field(arena, v, "name")};
            if (!uuid_ok(uuid) || !uuid_ok(pipeline)) continue;
            if (!k.name.len) k.name = S("step");
            k.status = host_name_field(arena, json_get(v, "state"), "name");
            k.conclusion = host_name_field(arena, json_path(v, "state.result"), "name");
            k.state = step_state(k.status, k.conclusion);
            if (k.state == HOST_CHECK_PENDING) k.conclusion = S("");
            k.started = host_time_field(v, "started_on");
            k.completed = host_time_field(v, "completed_on");
            k.job = str_fmt(arena, "%.*s %.*s", STR_ARG(pipeline), STR_ARG(uuid));
            (*out)[(*count)++] = k;
        }
    }
    scratch_end(scratch);
    return values != NULL;
}

bool bitbucket_req_step_log(Arena *arena, const HostClient *c, Str job, HostRequest *out) {
    *out = (HostRequest){0};
    usize space = str_find_char(job, ' ');
    if (space == STR_NPOS) return false;
    Str pipeline = str_sub(job, 0, space), step = str_sub(job, space + 1, job.len);
    if (!uuid_ok(pipeline) || !uuid_ok(step)) return false;
    ArenaMark scratch = scratch_begin(arena);
    bool ok = req_repo(arena, c, "GET", out, "pipelines/%.*s/steps/%.*s/log",
                       STR_ARG(host_escape(scratch.arena, pipeline, false)),
                       STR_ARG(host_escape(scratch.arena, step, false)));
    scratch_end(scratch);
    out->text = ok;
    return ok;
}

// --- comments -----------------------------------------------------------------------------

bool bitbucket_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page,
                            HostRequest *out) {
    *out = (HostRequest){0};
    return number && req_repo(arena, c, "GET", out, "pullrequests/%u/comments?pagelen=%u&page=%u",
                              number, page_size(c), MAX(page, 1u));
}

// Comments not yet published (the person's own, pending) and deleted ones are not shown.
static bool comment_from(Arena *arena, const JsonValue *v, BitbucketComment *b) {
    *b = (BitbucketComment){0}; // mutate: ignore (every field read is set below)
    HostComment *c = &b->c;
    c->id = host_id_field(v, "id");
    if (!c->id || json_bool(json_get(v, "deleted"), false) ||
        json_bool(json_get(v, "pending"), false))
        return false;
    c->in_reply_to = host_id_field(json_get(v, "parent"), "id");
    c->body = host_text_field(arena, json_get(v, "content"), "raw");
    c->author = user_of(arena, json_get(v, "user"));
    c->created = host_time_field(v, "created_on");
    c->url = host_url_field(arena, json_path(v, "links.html"), "href");
    const JsonValue *resolution = json_get(v, "resolution");
    b->resolved = resolution && resolution->type == JSON_OBJECT;
    const JsonValue *in = json_get(v, "inline");
    if (!in || in->type != JSON_OBJECT) return true;
    c->path = host_name_field(arena, in, "path");
    u32 to = host_line_field(in, "to"), from = host_line_field(in, "from");
    c->side = to ? HOST_SIDE_RIGHT : HOST_SIDE_LEFT;
    c->line = to ? to : from;
    if (json_bool(json_get(in, "outdated"), false)) c->line = 0;
    return true;
}

bool bitbucket_parse_comments(Arena *arena, Str json, BitbucketComment **out, u32 *count,
                              bool *more, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *values = page_values(scratch.arena, arena, json, more, error);
    if (values) {
        u32 n = MIN(values->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, BitbucketComment, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (comment_from(arena, values->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return values != NULL;
}

bool bitbucket_parse_comment(Arena *arena, Str json, BitbucketComment *out, Str *error) {
    *out = (BitbucketComment){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && comment_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (BitbucketComment){0};
        return host_fail(arena, error, "the answer is not a comment");
    }
    return ok;
}

bool bitbucket_req_comment(Arena *arena, const HostClient *c, u32 number, Str body,
                           const HostDraftComment *draft, u64 parent, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !body.len || body.len > HOST_MAX_TEXT) return false;
    bool lines = draft && draft->path.len;
    if (lines && (!draft->line || draft->path.len > HOST_MAX_NAME)) return false;
    if (!req_repo(arena, c, "POST", out, "pullrequests/%u/comments", number)) return false;
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "content");
    json_begin_object(&w);
    json_key(&w, "raw");
    json_write_str(&w, body);
    json_end_object(&w);
    if (lines) {
        // Bitbucket places a comment on one line: of several, the last.
        json_key(&w, "inline");
        json_begin_object(&w);
        json_key(&w, "path");
        json_write_str(&w, draft->path);
        json_key(&w, draft->side == HOST_SIDE_LEFT ? "from" : "to");
        json_write_int(&w, draft->line);
        json_end_object(&w);
    }
    if (parent) {
        json_key(&w, "parent");
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_int(&w, (i64)parent);
        json_end_object(&w);
    }
    json_end_object(&w);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

bool bitbucket_req_comment_delete(Arena *arena, const HostClient *c, u32 number, u64 comment,
                                  HostRequest *out) {
    *out = (HostRequest){0};
    return number && comment &&
           req_repo(arena, c, "DELETE", out, "pullrequests/%u/comments/%llu", number,
                    (unsigned long long)comment);
}

bool bitbucket_req_resolve(Arena *arena, const HostClient *c, u32 number, u64 comment,
                           bool resolved, HostRequest *out) {
    *out = (HostRequest){0};
    return number && comment &&
           req_repo(arena, c, resolved ? "POST" : "DELETE", out,
                    "pullrequests/%u/comments/%llu/resolve", number, (unsigned long long)comment);
}

bool bitbucket_req_verdict(Arena *arena, const HostClient *c, u32 number, HostReviewEvent event,
                           HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || (event != HOST_REVIEW_APPROVE && event != HOST_REVIEW_REQUEST_CHANGES))
        return false;
    return req_repo(arena, c, "POST", out, "pullrequests/%u/%s", number,
                    event == HOST_REVIEW_APPROVE ? "approve" : "request-changes");
}

// --- the verbs ---------------------------------------------------------------------------------

static bool fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!bitbucket_req_user(arena, c, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           bitbucket_parse_user(arena, res.body, login, error);
}

static bool fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count, Str *error) {
    Array(HostPull) all = {0};
    bool ok = true, more = true;
    for (u32 page = 1; ok && more && all.len < HOST_MAX_PULLS; page++) {
        HostRequest req;
        HostResponse res;
        HostPull *got = NULL;
        u32 n = 0;
        if (!bitbucket_req_pulls(arena, c, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             bitbucket_parse_pulls(arena, res.body, &got, &n, &more, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_PULLS - all.len));
        array_append(&all, got, n);
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all); // mutate: ignore (a leak, which ASan does not report on macOS)
    return ok;
}

static bool fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!bitbucket_req_pull(arena, c, number, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           bitbucket_parse_pull(arena, res.body, out, error);
}

// Every page of statuses or of a pipeline's steps, appended to `all`.
static bool fetch_check_pages(Arena *arena, const HostClient *c, Str sha, Str pipeline,
                              CheckList *all, Str *error) {
    bool ok = true, more = true;
    for (u32 page = 1; ok && more && all->len < HOST_MAX_CHECKS; page++) {
        HostRequest req;
        HostResponse res;
        HostCheck *got = NULL;
        u32 n = 0;
        bool made = pipeline.len ? bitbucket_req_steps(arena, c, pipeline, page, &req)
                                 : bitbucket_req_statuses(arena, c, sha, page, &req);
        if (!made) ok = host_bad_request(arena, error);
        ok =
            ok && host_ask(arena, c, &req, &res, error) &&
            (pipeline.len ? bitbucket_parse_steps(arena, res.body, pipeline, &got, &n, &more, error)
                          : bitbucket_parse_statuses(arena, res.body, &got, &n, &more, error));
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_CHECKS - all->len));
        array_append(all, got, n);
    }
    return ok;
}

bool bitbucket_req_commit(Arena *arena, const HostClient *c, Str sha, HostRequest *out) {
    *out = (HostRequest){0};
    return host_sha_ok(sha) && req_repo(arena, c, "GET", out, "commit/%.*s", STR_ARG(sha));
}

bool bitbucket_parse_commit(Arena *arena, Str json, Str *hash, Str *error) {
    *hash = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    Str h = json_str(json_get(v, "hash"), S(""));
    if (host_sha_ok(h)) *hash = str_dup(arena, h);
    scratch_end(scratch);
    if (v && !hash->len) return host_fail(arena, error, "the answer is not a commit");
    return v != NULL;
}

static bool fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                         Str *error) {
    HostRequest req;
    HostResponse res;
    // Bitbucket names a pull request's head by twelve digits; pipelines are found by all.
    if (sha.len < 40) {
        if (!bitbucket_req_commit(arena, c, sha, &req)) return host_bad_request(arena, error);
        if (!host_ask(arena, c, &req, &res, error) ||
            !bitbucket_parse_commit(arena, res.body, &sha, error))
            return false;
    }
    Str pipeline = S("");
    if (!bitbucket_req_pipelines(arena, c, sha, &req)) return host_bad_request(arena, error);
    // A repository without Pipelines refuses the question: its statuses are still asked.
    Str ignored;
    if (hosting_send(arena, c, &req, &res, error) && res.status >= 200 &&
        res.status <= 299) // mutate: ignore (an error answer holds no pipeline, so the statuses
                           // alone are read either way)
        bitbucket_parse_pipelines(arena, res.body, &pipeline, &ignored);
    else if (!res.status)
        return false;
    CheckList all = {0};
    bool ok = (!pipeline.len || fetch_check_pages(arena, c, sha, pipeline, &all, error)) &&
              fetch_check_pages(arena, c, sha, S(""), &all, error);
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_job_log(Arena *arena, const HostClient *c, Str job, Str *log, bool *truncated,
                          Str *error) {
    HostRequest req;
    HostResponse res;
    if (!bitbucket_req_step_log(arena, c, job, &req)) return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error)) return false;
    *log = res.body;
    if (truncated) *truncated = res.truncated;
    return true;
}

static bool no_rerun(Arena *arena, const HostClient *c, Str job, Str *error) {
    UNUSED(c), UNUSED(job);
    // hosting.c refuses first, from the table of what each service can do.
    return host_fail(arena, error, "Bitbucket cannot run one step again"); // mutate: ignore
}

// Every comment of a pull request, up to HOST_MAX_COMMENTS. A reply that does not repeat the
// lines it is about is given those of the comment it answers.
static bool fetch_comments(Arena *arena, const HostClient *c, u32 number, BitbucketComment **out,
                           u32 *count, Str *error) {
    Array(BitbucketComment) all = {0};
    bool ok = true, more = true;
    for (u32 page = 1; ok && more && all.len < HOST_MAX_COMMENTS; page++) {
        HostRequest req;
        HostResponse res;
        BitbucketComment *got = NULL;
        u32 n = 0;
        if (!bitbucket_req_comments(arena, c, number, page, &req))
            ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             bitbucket_parse_comments(arena, res.body, &got, &n, &more, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - all.len));
        array_append(&all, got, n);
    }
    for (usize i = 0; ok && i < all.len;
         i++) { // mutate: ignore (the first comment answers none that came before it)
        HostComment *reply_to = &all.items[i].c;
        if (reply_to->path.len || !reply_to->in_reply_to) continue;
        for (usize k = 0; k < i; k++) {
            const HostComment *parent = &all.items[k].c;
            if (parent->id != reply_to->in_reply_to) continue;
            reply_to->path = parent->path;
            reply_to->line = parent->line;
            reply_to->side = parent->side;
            break;
        }
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                          u32 *count, Str *error) {
    BitbucketComment *all;
    u32 n;
    if (!fetch_comments(arena, c, number, &all, &n, error)) return false;
    HostComment *list = arena_alloc_n(arena, HostComment, n ? n : 1);
    HostThreadState *states = arena_alloc_n(arena, HostThreadState, n ? n : 1);
    u32 kept = 0, state_count = 0; // mutate: ignore (an empty first state names no thread)
    for (u32 i = 0; i < n; i++) {
        if (!all[i].c.path.len) continue; // on no line: the conversation's
        list[kept++] = all[i].c;
        if (!all[i].c.in_reply_to)
            states[state_count++] =
                (HostThreadState){str_fmt(arena, "%llu", (unsigned long long)all[i].c.id),
                                  all[i].c.id, all[i].resolved};
    }
    *count = hosting_threads(arena, list, kept, out);
    hosting_threads_apply(*out, *count, states, state_count);
    return true;
}

static bool resolve_thread(Arena *arena, const HostClient *c, u32 number, Str thread_node_id,
                           bool resolved, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!bitbucket_req_resolve(arena, c, number, host_job_number(thread_node_id), resolved, &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error);
}

static bool no_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out, u32 *count,
                      Str *pull_node_id, Str *error) {
    UNUSED(c), UNUSED(number), UNUSED(out), UNUSED(count), UNUSED(pull_node_id);
    return host_fail(arena, error,
                     "Bitbucket keeps no viewed marks"); // mutate: ignore (hosting.c asks first)
}

static bool no_set_viewed(Arena *arena, const HostClient *c, Str node, Str path, bool viewed,
                          Str *error) {
    UNUSED(c), UNUSED(node), UNUSED(path), UNUSED(viewed);
    return host_fail(arena, error,
                     "Bitbucket keeps no viewed marks"); // mutate: ignore (hosting.c asks first)
}

static bool fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                        Str *error) {
    BitbucketComment *all;
    u32 n;
    if (!fetch_comments(arena, c, number, &all, &n, error)) return false;
    *out = arena_alloc_n(arena, HostNote, n ? n : 1);
    for (u32 i = 0; i < n; i++) {
        const HostComment *m = &all[i].c;
        if (!m->path.len)
            (*out)[(*count)++] = (HostNote){m->id, m->body, m->author, m->created, m->url};
    }
    return true;
}

// A comment made; *id is its.
static bool comment(Arena *arena, const HostClient *c, u32 number, Str body,
                    const HostDraftComment *draft, u64 parent, BitbucketComment *made, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!bitbucket_req_comment(arena, c, number, body, draft, parent, &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           bitbucket_parse_comment(arena, res.body, made, error);
}

static bool post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                      Str *error) {
    BitbucketComment made;
    if (!comment(arena, c, number, body, NULL, 0, &made, error)) return false;
    *out = (HostNote){made.c.id, made.c.body, made.c.author, made.c.created, made.c.url};
    return true;
}

static bool reply(Arena *arena, const HostClient *c, u32 number, u64 first, Str thread_node_id,
                  Str body, HostComment *out, Str *error) {
    UNUSED(thread_node_id);
    BitbucketComment made;
    if (!first) return host_bad_request(arena, error);
    if (!comment(arena, c, number, body, NULL, first, &made, error)) return false;
    *out = made.c;
    return true;
}

static bool submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                          u64 *id, Str *error) {
    Array(u64) made = {0};
    bool ok = true;
    for (u32 i = 0; ok && i < review->comment_count; i++) {
        BitbucketComment one = {0};
        ok = comment(arena, c, number, review->comments[i].body, &review->comments[i], 0, &one,
                     error);
        if (ok) array_push(&made, one.c.id);
    }
    if (ok && review->body.len) {
        BitbucketComment one = {0};
        ok = comment(arena, c, number, review->body, NULL, 0, &one, error);
        if (ok) array_push(&made, one.c.id);
    }
    HostRequest req;
    HostResponse res;
    if (ok && review->event != HOST_REVIEW_COMMENT)
        ok = bitbucket_req_verdict(arena, c, number, review->event, &req) &&
             host_ask(arena, c, &req, &res, error);
    // A review is all or nothing: what was said of it before a failure is taken back.
    for (usize i = 0; !ok && i < made.len; i++) {
        Str ignored;
        if (bitbucket_req_comment_delete(arena, c, number, made.items[i], &req))
            hosting_send(arena, c, &req, &res, &ignored);
    }
    array_free(&made);
    *id = 0;
    return ok;
}

const HostVerbs k_bitbucket_verbs = {
    fetch_user,  fetch_pulls,   fetch_pull,     fetch_checks, fetch_job_log,
    no_rerun,    fetch_threads, resolve_thread, no_viewed,    no_set_viewed,
    fetch_notes, post_note,     submit_review,  reply,
};
