// GitHub, behind net/hosting.h: its REST API and, for what only that offers (resolved threads,
// viewed files), its GraphQL API.
#include "net/hosting_wire.h"

#include "base/array.h"
#include "base/json.h"

#include <string.h>

#define MAX_ID 9007199254740992.0 // integers a JSON number holds exactly







static bool req_repo(Arena *arena, const HostClient *c, const char *method, Str tail,
                     HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, false)) return false;
    out->method = method;
    out->url = str_fmt(arena, "%.*s/repos/%.*s/%.*s/%.*s", STR_ARG(c->api_base), STR_ARG(c->owner),
                       STR_ARG(c->repo), STR_ARG(tail));
    return true;
}

static Str graphql_url(Arena *arena, Str base) {
    // An installation of one's own serves REST under /api/v3 and GraphQL under /api/graphql.
    if (str_ends_with(base, S("/api/v3"))) base = str_sub(base, 0, base.len - 3);
    return str_fmt(arena, "%.*s/graphql", STR_ARG(base));
}

typedef struct Variable {
    const char *name;
    Str text;   // a string, when number is 0 and !null
    u32 number; // a number, when not 0
    bool null;
} Variable;

static bool req_graphql(Arena *arena, const HostClient *c, const char *query, const Variable *vars,
                        u32 count, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, false)) return false;
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, str_from_cstr(query));
    json_key(&w, "variables");
    json_begin_object(&w);
    for (u32 i = 0; i < count; i++) {
        json_key(&w, vars[i].name);
        if (vars[i].null)
            json_write_null(&w);
        else if (vars[i].number)
            json_write_int(&w, vars[i].number);
        else
            json_write_str(&w, vars[i].text);
    }
    json_end_object(&w);
    json_end_object(&w);
    out->method = "POST";
    out->url = graphql_url(arena, c->api_base);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

// The object under data.repository.pullRequest of a GraphQL answer, or failure with the
// service's message.
static const JsonValue *graphql_data(Arena *scratch, Arena *arena, Str json, Str *error) {
    const JsonValue *root = host_parse_json(scratch, arena, json, JSON_OBJECT, error);
    if (!root) return NULL;
    const JsonValue *errors = json_get(root, "errors");
    if (errors && errors->type == JSON_ARRAY && errors->item_count) {
        Str m = host_message_text(arena, json_str(json_get(json_at(errors, 0), "message"), S("")),
                                  S(""));
        host_fail(arena, error, "the service refused: %.*s", STR_ARG(m));
        return NULL;
    }
    const JsonValue *data = json_get(root, "data");
    if (!data || data->type != JSON_OBJECT) {
        host_fail(arena, error, "the answer is not what was asked for");
        return NULL;
    }
    return data;
}

static const JsonValue *graphql_pull(Arena *scratch, Arena *arena, Str json, Str *error) {
    const JsonValue *data = graphql_data(scratch, arena, json, error);
    if (!data) return NULL;
    const JsonValue *pull = json_path(data, "repository.pullRequest");
    if (!pull || pull->type != JSON_OBJECT) {
        host_fail(arena, error, "there is no such pull request");
        return NULL;
    }
    return pull;
}

// The cursor of the page after this one, or empty.
static Str next_cursor(Arena *arena, const JsonValue *connection) {
    const JsonValue *info = json_get(connection, "pageInfo");
    if (!json_bool(json_get(info, "hasNextPage"), false)) return S("");
    Str cursor = json_str(json_get(info, "endCursor"), S(""));
    return cursor.len > HOST_MAX_NAME ? S("") : str_dup(arena, cursor);
}

bool github_parse_done(Arena *arena, Str json, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    bool ok = graphql_data(scratch.arena, arena, json, error) != NULL;
    scratch_end(scratch);
    return ok;
}

// --- the signed-in user -------------------------------------------------------------

bool github_req_user(Arena *arena, const HostClient *c, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, false)) return false;
    out->method = "GET";
    out->url = str_fmt(arena, "%.*s/user", STR_ARG(c->api_base));
    return true;
}

bool github_parse_user(Arena *arena, Str json, Str *login, Str *error) {
    *login = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *login = host_name_field(arena, v, "login");
    scratch_end(scratch);
    if (v && !login->len) return host_fail(arena, error, "the answer names no user");
    return v != NULL;
}

// --- pull requests --------------------------------------------------------------------

static bool pull_from(Arena *arena, const JsonValue *v, HostPull *p) {
    *p = (HostPull){0};
    const JsonValue *head = json_get(v, "head");
    u64 number = host_whole(json_get(v, "number"), (f64)UINT32_MAX);
    if (!number || !head) return false;
    p->number = (u32)number;
    p->head_ref = host_name_field(arena, head, "ref");
    p->head_sha = host_name_field(arena, head, "sha");
    if (!p->head_ref.len || !p->head_sha.len) return false;
    p->title = host_name_field(arena, v, "title");
    p->author = host_name_field(arena, json_get(v, "user"), "login");
    p->base_ref = host_name_field(arena, json_get(v, "base"), "ref");
    p->node_id = host_name_field(arena, v, "node_id");
    p->url = host_url_field(arena, v, "html_url");
    p->body = host_text_field(arena, v, "body");
    p->draft = json_bool(json_get(v, "draft"), false);
    p->updated = host_time_field(v, "updated_at");
    const JsonValue *reviewers = json_get(v, "requested_reviewers");
    u32 n = reviewers && reviewers->type == JSON_ARRAY ? reviewers->item_count : 0;
    n = MIN(n, (u32)HOST_MAX_REVIEWERS);
    p->reviewers = arena_alloc_n(arena, Str, n ? n : 1);
    for (u32 i = 0; i < n; i++) {
        Str login = host_name_field(arena, reviewers->items[i], "login");
        if (login.len) p->reviewers[p->reviewer_count++] = login;
    }
    return true;
}

bool github_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out) {
    ArenaMark scratch = scratch_begin(arena);
    Str tail =
        str_fmt(scratch.arena, "pulls?state=open&sort=updated&direction=desc&per_page=%u&page=%u",
                host_page_size(c, HOST_PAGE), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

bool github_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_PULLS);
        *out = arena_alloc_n(arena, HostPull, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (pull_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool github_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out) {
    *out = (HostRequest){0};
    ArenaMark scratch = scratch_begin(arena);
    bool ok = number && req_repo(arena, c, "GET", str_fmt(scratch.arena, "pulls/%u", number), out);
    scratch_end(scratch);
    return ok;
}

bool github_parse_pull(Arena *arena, Str json, HostPull *out, Str *error) {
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

// --- checks -----------------------------------------------------------------------------

bool github_req_checks(Arena *arena, const HostClient *c, Str sha, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_sha_ok(sha)) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "commits/%.*s/check-runs?per_page=%u&page=%u", STR_ARG(sha),
                       host_page_size(c, HOST_PAGE), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

static bool check_from(Arena *arena, const JsonValue *v, HostCheck *k) {
    *k = (HostCheck){0};
    k->id = host_id_field(v, "id");
    k->name = host_name_field(arena, v, "name");
    if (!k->id || !k->name.len) return false;
    k->status = host_name_field(arena, v, "status");
    k->conclusion = host_name_field(arena, v, "conclusion");
    k->state = hosting_check_state(k->status, k->conclusion);
    k->started = host_time_field(v, "started_at");
    k->completed = host_time_field(v, "completed_at");
    k->url = host_url_field(arena, v, "html_url");
    // A job of GitHub Actions has a log; another app's check run has none.
    if (str_eq(json_str(json_path(v, "app.slug"), S("")), S("github-actions")))
        k->job = str_fmt(arena, "%llu", (unsigned long long)k->id);
    return true;
}

bool github_parse_checks(Arena *arena, Str json, HostCheck **out, u32 *count, u32 *total,
                         Str *error) {
    *out = NULL;
    *count = *total = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    const JsonValue *runs = json_get(v, "check_runs");
    bool ok = runs && runs->type == JSON_ARRAY;
    if (ok) {
        u32 n = MIN(runs->item_count, (u32)HOST_MAX_CHECKS);
        *out = arena_alloc_n(arena, HostCheck, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (check_from(arena, runs->items[i], &(*out)[*count])) (*count)++;
        *total = (u32)host_whole(json_get(v, "total_count"), (f64)UINT32_MAX);
        if (*total < *count) *total = *count;
    }
    scratch_end(scratch);
    if (v && !ok) return host_fail(arena, error, "the answer holds no checks");
    return ok;
}

static bool req_job(Arena *arena, const HostClient *c, u64 job, const char *method,
                    const char *what, HostRequest *out) {
    *out = (HostRequest){0};
    if (!job) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "actions/jobs/%llu/%s", (unsigned long long)job, what);
    bool ok = req_repo(arena, c, method, tail, out);
    scratch_end(scratch);
    return ok;
}

bool github_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    if (!req_job(arena, c, job, "GET", "logs", out)) return false;
    out->text = true;
    return true;
}

bool github_req_job_rerun(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    return req_job(arena, c, job, "POST", "rerun", out);
}

// --- review comments -----------------------------------------------------------------------

static bool comment_from(Arena *arena, const JsonValue *v, HostComment *c) {
    *c = (HostComment){0};
    c->id = host_id_field(v, "id");
    c->path = host_name_field(arena, v, "path");
    if (!c->id || !c->path.len) return false;
    c->in_reply_to = host_id_field(v, "in_reply_to_id");
    c->line = host_line_field(v, "line");
    c->start_line = host_line_field(v, "start_line");
    c->side =
        str_eq(json_str(json_get(v, "side"), S("")), S("LEFT")) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
    c->body = host_text_field(arena, v, "body");
    c->author = host_name_field(arena, json_get(v, "user"), "login");
    c->created = host_time_field(v, "created_at");
    c->commit_id = host_name_field(arena, v, "commit_id");
    c->url = host_url_field(arena, v, "html_url");
    return true;
}

bool github_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page,
                         HostRequest *out) {
    *out = (HostRequest){0};
    if (!number) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail =
        str_fmt(scratch.arena, "pulls/%u/comments?sort=created&direction=asc&per_page=%u&page=%u",
                number, host_page_size(c, HOST_PAGE), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

// --- the conversation ------------------------------------------------------------------------

static bool note_from(Arena *arena, const JsonValue *v, HostNote *n) {
    *n = (HostNote){0};
    n->id = host_id_field(v, "id");
    if (!n->id) return false;
    n->body = host_text_field(arena, v, "body");
    n->author = host_name_field(arena, json_get(v, "user"), "login");
    n->created = host_time_field(v, "created_at");
    n->url = host_url_field(arena, v, "html_url");
    return true;
}

bool github_req_notes(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "issues/%u/comments?per_page=%u&page=%u", number,
                       host_page_size(c, HOST_PAGE), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

bool github_parse_notes(Arena *arena, Str json, HostNote **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, HostNote, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (note_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool github_parse_note(Arena *arena, Str json, HostNote *out, Str *error) {
    *out = (HostNote){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && note_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostNote){0};
        return host_fail(arena, error, "the answer is not a comment");
    }
    return ok;
}

bool github_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !body.len || body.len > HOST_MAX_TEXT) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "issues/%u/comments", number);
    bool ok = req_repo(arena, c, "POST", tail, out);
    scratch_end(scratch);
    if (!ok) return false;
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "body");
    json_write_str(&w, body);
    json_end_object(&w);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

bool github_parse_comments(Arena *arena, Str json, HostComment **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, HostComment, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (comment_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool github_parse_comment(Arena *arena, Str json, HostComment *out, Str *error) {
    *out = (HostComment){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && comment_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostComment){0};
        return host_fail(arena, error, "the answer is not a comment");
    }
    return ok;
}

static const char k_query_threads[] =
    "query($owner:String!,$repo:String!,$number:Int!,$first:Int!,$after:String){"
    "repository(owner:$owner,name:$repo){pullRequest(number:$number){"
    "reviewThreads(first:$first,after:$after){pageInfo{hasNextPage endCursor}"
    "nodes{id isResolved comments(first:1){nodes{databaseId}}}}}}}";

static const char k_query_viewed[] =
    "query($owner:String!,$repo:String!,$number:Int!,$first:Int!,$after:String){"
    "repository(owner:$owner,name:$repo){pullRequest(number:$number){id "
    "files(first:$first,after:$after){pageInfo{hasNextPage endCursor}"
    "nodes{path viewerViewedState}}}}}";

static bool req_page(Arena *arena, const HostClient *c, const char *query, u32 number, Str cursor,
                     HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || cursor.len > HOST_MAX_NAME) return false;
    Variable vars[] = {
        {.name = "owner", .text = c->owner},
        {.name = "repo", .text = c->repo},
        {.name = "number", .number = number},
        {.name = "first", .number = host_page_size(c, HOST_PAGE)},
        {.name = "after", .text = cursor, .null = !cursor.len},
    };
    return req_graphql(arena, c, query, vars, ARRAY_LEN(vars), out);
}

bool github_req_thread_states(Arena *arena, const HostClient *c, u32 number, Str cursor,
                              HostRequest *out) {
    return req_page(arena, c, k_query_threads, number, cursor, out);
}

bool github_parse_thread_states(Arena *arena, Str json, HostThreadState **out, u32 *count,
                                Str *next, Str *error) {
    *out = NULL;
    *count = 0;
    *next = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *pull = graphql_pull(scratch.arena, arena, json, error);
    const JsonValue *threads = json_get(pull, "reviewThreads");
    const JsonValue *nodes = json_get(threads, "nodes");
    bool ok = nodes && nodes->type == JSON_ARRAY;
    if (ok) {
        u32 n = MIN(nodes->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, HostThreadState, n ? n : 1);
        for (u32 i = 0; i < n; i++) {
            const JsonValue *node = nodes->items[i];
            HostThreadState s = {.node_id = host_name_field(arena, node, "id")};
            s.resolved = json_bool(json_get(node, "isResolved"), false);
            s.first_comment =
                host_id_field(json_at(json_path(node, "comments.nodes"), 0), "databaseId");
            if (s.node_id.len) (*out)[(*count)++] = s;
        }
        *next = next_cursor(arena, threads);
    }
    scratch_end(scratch);
    if (pull && !ok) return host_fail(arena, error, "the answer holds no threads");
    return ok;
}

bool github_req_thread_resolve(Arena *arena, const HostClient *c, Str thread_node_id, bool resolved,
                               HostRequest *out) {
    *out = (HostRequest){0};
    if (!thread_node_id.len || thread_node_id.len > HOST_MAX_NAME) return false;
    const char *query =
        resolved
            ? "mutation($id:ID!){resolveReviewThread(input:{threadId:$id}){thread{id isResolved}}}"
            : "mutation($id:ID!){unresolveReviewThread(input:{threadId:$id}){thread{id "
              "isResolved}}}";
    Variable vars[] = {{.name = "id", .text = thread_node_id}};
    return req_graphql(arena, c, query, vars, ARRAY_LEN(vars), out);
}

// --- viewed files ------------------------------------------------------------------------------

bool github_req_viewed(Arena *arena, const HostClient *c, u32 number, Str cursor,
                       HostRequest *out) {
    return req_page(arena, c, k_query_viewed, number, cursor, out);
}

bool github_parse_viewed(Arena *arena, Str json, HostFileView **out, u32 *count, Str *pull_node_id,
                         Str *next, Str *error) {
    *out = NULL;
    *count = 0;
    *next = *pull_node_id = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *pull = graphql_pull(scratch.arena, arena, json, error);
    const JsonValue *files = json_get(pull, "files");
    const JsonValue *nodes = json_get(files, "nodes");
    bool ok = nodes && nodes->type == JSON_ARRAY;
    if (ok) {
        u32 n = MIN(nodes->item_count, (u32)HOST_MAX_FILES);
        *out = arena_alloc_n(arena, HostFileView, n ? n : 1);
        for (u32 i = 0; i < n; i++) {
            const JsonValue *node = nodes->items[i];
            Str state = json_str(json_get(node, "viewerViewedState"), S(""));
            HostFileView f = {.path = host_name_field(arena, node, "path")};
            f.state = str_eq(state, S("VIEWED"))      ? HOST_VIEWED
                      : str_eq(state, S("DISMISSED")) ? HOST_VIEWED_DISMISSED
                                                      : HOST_UNVIEWED;
            if (f.path.len) (*out)[(*count)++] = f;
        }
        *pull_node_id = host_name_field(arena, pull, "id");
        *next = next_cursor(arena, files);
    }
    scratch_end(scratch);
    if (pull && !ok) return host_fail(arena, error, "the answer holds no files");
    return ok;
}

bool github_req_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path,
                           bool viewed, HostRequest *out) {
    *out = (HostRequest){0};
    if (!pull_node_id.len || pull_node_id.len > HOST_MAX_NAME) return false;
    if (!path.len || path.len > HOST_MAX_NAME) return false;
    const char *query =
        viewed ? "mutation($id:ID!,$path:String!){markFileAsViewed(input:{pullRequestId:$id,"
                 "path:$path}){clientMutationId}}"
               : "mutation($id:ID!,$path:String!){unmarkFileAsViewed(input:{pullRequestId:$id,"
                 "path:$path}){clientMutationId}}";
    Variable vars[] = {{.name = "id", .text = pull_node_id}, {.name = "path", .text = path}};
    return req_graphql(arena, c, query, vars, ARRAY_LEN(vars), out);
}

// --- reviews -----------------------------------------------------------------------------------

static const char *side_name(HostSide side) {
    return side == HOST_SIDE_LEFT ? "LEFT" : "RIGHT";
}

bool github_req_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                       HostRequest *out, Str *error) {
    *out = (HostRequest){0};
    if (!number || !host_client_ok(c, false))
        return host_fail(arena, error, "there is no such pull request");
    const char *problem = hosting_review_problem(review);
    if (problem) return host_fail(arena, error, "%s", problem);
    static const char *const k_events[] = {
        [HOST_REVIEW_COMMENT] = "COMMENT",
        [HOST_REVIEW_APPROVE] = "APPROVE",
        [HOST_REVIEW_REQUEST_CHANGES] = "REQUEST_CHANGES",
    };
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "commit_id");
    json_write_str(&w, review->commit_id);
    json_key(&w, "event");
    json_write_str(&w, str_from_cstr(k_events[review->event]));
    json_key(&w, "body");
    json_write_str(&w, review->body);
    json_key(&w, "comments");
    json_begin_array(&w);
    for (u32 i = 0; i < review->comment_count; i++) {
        const HostDraftComment *d = &review->comments[i];
        json_begin_object(&w);
        json_key(&w, "path");
        json_write_str(&w, d->path);
        json_key(&w, "line");
        json_write_int(&w, d->line);
        json_key(&w, "side");
        json_write_str(&w, str_from_cstr(side_name(d->side)));
        if (d->start_line) {
            json_key(&w, "start_line");
            json_write_int(&w, d->start_line);
            json_key(&w, "start_side");
            json_write_str(&w, str_from_cstr(side_name(d->side)));
        }
        json_key(&w, "body");
        json_write_str(&w, d->body);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    ArenaMark scratch = scratch_begin(arena);
    req_repo(arena, c, "POST", str_fmt(scratch.arena, "pulls/%u/reviews", number), out);
    scratch_end(scratch);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

bool github_parse_review(Arena *arena, Str json, u64 *id, Str *error) {
    *id = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *id = host_id_field(v, "id");
    scratch_end(scratch);
    if (v && !*id) return host_fail(arena, error, "the answer is not a review");
    return v != NULL;
}

bool github_req_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
                      HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !comment || !body.len || body.len > HOST_MAX_TEXT) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "pulls/%u/comments/%llu/replies", number,
                       (unsigned long long)comment);
    bool ok = req_repo(arena, c, "POST", tail, out);
    scratch_end(scratch);
    if (!ok) return false;
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "body");
    json_write_str(&w, body);
    json_end_object(&w);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

// --- the verbs ---------------------------------------------------------------------------------

static bool fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_user(arena, c, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           github_parse_user(arena, res.body, login, error);
}

static bool fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    Array(HostPull) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_PULLS; page++) {
        HostRequest req;
        HostResponse res;
        HostPull *got = NULL;
        u32 n = 0;
        if (!github_req_pulls(arena, c, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_pulls(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_PULLS - all.len));
        array_append(&all, got, n);
        if (n < host_page_size(c, HOST_PAGE)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = arena_alloc_n(arena, HostPull, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_pull(arena, c, number, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) && github_parse_pull(arena, res.body, out, error);
}

static bool fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                         Str *error) {
    *out = NULL;
    *count = 0;
    Array(HostCheck) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_CHECKS; page++) {
        HostRequest req;
        HostResponse res;
        HostCheck *got = NULL;
        u32 n = 0, total = 0;
        if (!github_req_checks(arena, c, sha, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_checks(arena, res.body, &got, &n, &total, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_CHECKS - all.len));
        array_append(&all, got, n);
        if (n < host_page_size(c, HOST_PAGE) || all.len >= total) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = arena_alloc_n(arena, HostCheck, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_job_log(Arena *arena, const HostClient *c, Str job, Str *log, bool *truncated,
                          Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_job_log(arena, c, host_job_number(job), &req))
        return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error)) return false;
    *log = res.body;
    if (truncated) *truncated = res.truncated;
    return true;
}

static bool rerun_job(Arena *arena, const HostClient *c, Str job, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_job_rerun(arena, c, host_job_number(job), &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error);
}

static bool fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                          u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    Array(HostComment) all = {0};
    Array(HostThreadState) states = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_COMMENTS; page++) {
        HostRequest req;
        HostResponse res;
        HostComment *got = NULL;
        u32 n = 0;
        if (!github_req_comments(arena, c, number, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_comments(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - all.len));
        array_append(&all, got, n);
        if (n < host_page_size(c, HOST_PAGE)) break;
    }
    Str cursor = S("");
    while (ok && all.len && states.len < HOST_MAX_COMMENTS) {
        HostRequest req;
        HostResponse res;
        HostThreadState *got = NULL;
        u32 n = 0;
        if (!github_req_thread_states(arena, c, number, cursor, &req))
            ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_thread_states(arena, res.body, &got, &n, &cursor, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - states.len));
        array_append(&states, got, n);
        // A page that brings nothing would be asked for again for ever.
        if (!cursor.len || !n) break;
    }
    if (ok) {
        HostComment *comments = arena_alloc_n(arena, HostComment, all.len ? all.len : 1);
        if (all.len) memcpy(comments, all.items, all.len * sizeof *comments);
        *count = hosting_threads(arena, comments, (u32)all.len, out);
        hosting_threads_apply(*out, *count, states.items, (u32)states.len);
    }
    array_free(&all);
    array_free(&states);
    return ok;
}

// A change asked through GraphQL, which answers 200 even when it refuses.
static bool change(Arena *arena, const HostClient *c, const HostRequest *req, Str *error) {
    HostResponse res;
    return host_ask(arena, c, req, &res, error) && github_parse_done(arena, res.body, error);
}

static bool resolve_thread(Arena *arena, const HostClient *c, u32 number, Str thread_node_id,
                           bool resolved, Str *error) {
    UNUSED(number);
    HostRequest req;
    if (!github_req_thread_resolve(arena, c, thread_node_id, resolved, &req))
        return host_bad_request(arena, error);
    return change(arena, c, &req, error);
}

static bool fetch_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out,
                         u32 *count, Str *pull_node_id, Str *error) {
    *out = NULL;
    *count = 0;
    *pull_node_id = S("");
    Array(HostFileView) all = {0};
    Str cursor = S("");
    bool ok = true;
    while (ok && all.len < HOST_MAX_FILES) {
        HostRequest req;
        HostResponse res;
        HostFileView *got = NULL;
        u32 n = 0;
        if (!github_req_viewed(arena, c, number, cursor, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_viewed(arena, res.body, &got, &n, pull_node_id, &cursor, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_FILES - all.len));
        array_append(&all, got, n);
        if (!cursor.len || !n) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = arena_alloc_n(arena, HostFileView, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path, bool viewed,
                       Str *error) {
    HostRequest req;
    if (!github_req_set_viewed(arena, c, pull_node_id, path, viewed, &req))
        return host_bad_request(arena, error);
    return change(arena, c, &req, error);
}

static bool submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                          u64 *id, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_review(arena, c, number, review, &req, error)) return false;
    return host_ask(arena, c, &req, &res, error) && github_parse_review(arena, res.body, id, error);
}

static bool fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                        Str *error) {
    *out = NULL;
    *count = 0;
    Array(HostNote) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_COMMENTS; page++) {
        HostRequest req;
        HostResponse res;
        HostNote *got = NULL;
        u32 n = 0;
        if (!github_req_notes(arena, c, number, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             github_parse_notes(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - all.len));
        array_append(&all, got, n);
        if (n < host_page_size(c, HOST_PAGE)) break;
    }
    if (ok) {
        *out = arena_alloc_n(arena, HostNote, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
        *count = (u32)all.len;
    }
    array_free(&all);
    return ok;
}

static bool post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                      Str *error) {
    HostRequest req;
    HostResponse res;
    if (!github_req_note(arena, c, number, body, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) && github_parse_note(arena, res.body, out, error);
}

static bool reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str thread_node_id,
                  Str body, HostComment *out, Str *error) {
    UNUSED(thread_node_id);
    HostRequest req;
    HostResponse res;
    if (!github_req_reply(arena, c, number, comment, body, &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           github_parse_comment(arena, res.body, out, error);
}

const HostVerbs k_github_verbs = {
    fetch_user,  fetch_pulls,   fetch_pull,     fetch_checks, fetch_job_log,
    rerun_job,   fetch_threads, resolve_thread, fetch_viewed, set_viewed,
    fetch_notes, post_note,     submit_review,  reply,
};
