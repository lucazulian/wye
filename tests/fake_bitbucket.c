// A scripted Bitbucket Cloud for the tests: its REST API, 2.0, for one repository, acme/widgets,
// as seen by "ada" (users are named by their nickname). See fake_serve.h for how it is run and
// what it writes down.
//
// What it holds:
//   pull requests  #12 "Add a relay timeout" by ada (relay-timeout)
//                  #15 "Fix the session handshake" by grace (fix-handshake), review asked of
//                      ada; its commit has a status "lint" passed, one of Pipelines' own (not
//                      shown), and pipeline {0000-0015}: steps build passed, test failed
//                  #17 "Rework the operation codec" by linus (codec-rework), a draft
//   comments of #15  501 by ada on src/collab/session.c:88, answered by 502 (grace): resolved
//                    503 by linus on src/collab/session.c:124, answered by 505 (ada), a reply
//                        that does not repeat its line
//                    504 by ada on the old src/collab/net.c:40
//                    506 by grace on tests/test_collab.c, outdated
//                    801 by linus on no line; 507 deleted; 508 ada's, not yet published
//   step logs      /pipelines/P/steps/S/log redirects to /blob/S; the test step's names
//                  tests/test_collab.c:214
//
// A pull request names its head by twelve digits, as Bitbucket does; /commit/SHORT gives the
// whole hash. Lists come in pages of `pagelen` with a "next" link. Comments, replies, resolved
// threads, approvals and requests for changes change what it answers afterwards. Requests need
// a token: none is 401, "expired" is 401. Approving one's own pull request (#12) is 400. A
// comment whose text is "refuse" is 400.
#include "fake_serve.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ME "ada"
#define SHA_12 "a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1"
#define SHA_15 "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2"
#define SHA_17 "c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3"
#define PIPELINE "{0000-0015}"
#define PIPELINE_URL "%7B0000-0015%7D"
#define MAX_COMMENTS 512

typedef struct Pull {
    int id;
    const char *title, *author, *branch, *sha, *body, *updated, *reviewer;
    bool draft;
} Pull;

static const Pull k_pulls[] = {
    {15, "Fix the session handshake", "grace", "fix-handshake", SHA_15,
     "The guest sent its hello before the relay had answered.\n\nFixes the race in "
     "`session_open`.",
     "2026-12-10T09:30:00Z", ME, false},
    {12, "Add a relay timeout", ME, "relay-timeout", SHA_12,
     "Gives up on a relay that does not answer.", "2026-12-09T16:05:00Z", "linus", false},
    {17, "Rework the operation codec", "linus", "codec-rework", SHA_17,
     "Not ready: the decoder still copies.", "2026-12-08T11:00:00Z", "grace", true},
};

typedef struct Step {
    const char *uuid, *url_uuid, *name, *state, *result;
} Step;

static Step g_steps[] = {
    {"{0000-0001}", "%7B0000-0001%7D", "build", "COMPLETED", "SUCCESSFUL"},
    {"{0000-0002}", "%7B0000-0002%7D", "test", "COMPLETED", "FAILED"},
};

typedef struct Comment {
    long long id, parent;
    int pull, to, from;
    bool has_inline, outdated, deleted, pending, resolved;
    char path[128], author[32];
    char *body;
} Comment;

static Comment g_comments[MAX_COMMENTS];
static int g_comment_count;
static long long g_next_comment = 901;
static char g_verdicts[256]; // "approve 15;request-changes 15;..."

static const char k_log[] =
    "+ make test\n"
    "[1/3] Building C object src/collab/session.c.o\n"
    "src/collab/session.c:88:14: warning: unused variable 'left' [-Wunused-variable]\n"
    "\x1b[31mFAILED\x1b[0m collab_session_reopens\n"
    "tests/test_collab.c:214: CHECK failed: session_state(s) == SESSION_OPEN\n"
    "412 passed, 2 failed\n";

static Comment *add(long long id, long long parent, int pull, const char *author, Str body) {
    if (g_comment_count == MAX_COMMENTS) return NULL;
    Comment *c = &g_comments[g_comment_count++];
    *c = (Comment){.id = id, .parent = parent, .pull = pull};
    snprintf(c->author, sizeof c->author, "%s", author);
    c->body = fake_strdup(body);
    return c;
}

static Comment *on_line(Comment *c, const char *path, int to, int from) {
    c->has_inline = true;
    snprintf(c->path, sizeof c->path, "%s", path);
    c->to = to;
    c->from = from;
    return c;
}

static void seed(void) {
    on_line(add(501, 0, 15, ME, S("`left` is never read.")), "src/collab/session.c", 88, 0)
        ->resolved = true;
    on_line(add(502, 501, 15, "grace", S("Removed.")), "src/collab/session.c", 88, 0);
    on_line(add(503, 0, 15, "linus",
                S("Should this loop give up after the timeout?\n\nIt spins while the relay is "
                  "away.")),
            "src/collab/session.c", 124, 0);
    on_line(add(504, 0, 15, ME, S("Why was this check dropped?")), "src/collab/net.c", 0, 40);
    add(505, 503, 15, ME, S("I think so too."));
    on_line(add(506, 0, 15, "grace", S("This test was flaky.")), "tests/test_collab.c", 214, 0)
        ->outdated = true;
    add(507, 0, 15, "linus", S("(deleted)"))->deleted = true;
    add(508, 0, 15, ME, S("A draft of mine."))->pending = true;
    add(801, 0, 15, "linus", S("Can this wait for the release?"));
}

// --- what is served -------------------------------------------------------------------

static const Pull *find_pull(long long id) {
    for (usize i = 0; i < ARRAY_LEN(k_pulls); i++)
        if (k_pulls[i].id == id) return &k_pulls[i];
    return NULL;
}

static void key_user(JsonWriter *w, const char *key, const char *nickname) {
    json_key(w, key);
    json_begin_object(w);
    fake_key_str(w, "type", "user");
    fake_key_str(w, "nickname", nickname);
    fake_key_str(w, "display_name", nickname);
    json_end_object(w);
}

static void key_link(JsonWriter *w, const char *url) {
    json_key(w, "links");
    json_begin_object(w);
    json_key(w, "html");
    json_begin_object(w);
    fake_key_str(w, "href", url);
    json_end_object(w);
    json_end_object(w);
}

static void key_branch(JsonWriter *w, const char *key, const char *branch, const char *sha) {
    json_key(w, key);
    json_begin_object(w);
    json_key(w, "branch");
    json_begin_object(w);
    fake_key_str(w, "name", branch);
    json_end_object(w);
    if (sha) {
        char short_sha[13];
        snprintf(short_sha, sizeof short_sha, "%s", sha);
        json_key(w, "commit");
        json_begin_object(w);
        fake_key_str(w, "hash", short_sha);
        json_end_object(w);
    }
    json_end_object(w);
}

static void write_pull(JsonWriter *w, const Pull *p, bool whole) {
    char url[128];
    snprintf(url, sizeof url, "https://bitbucket.org/acme/widgets/pull-requests/%d", p->id);
    json_begin_object(w);
    fake_key_str(w, "type", "pullrequest");
    fake_key_int(w, "id", p->id);
    fake_key_str(w, "title", p->title);
    fake_key_str(w, "description", p->body);
    fake_key_str(w, "state", "OPEN");
    key_user(w, "author", p->author);
    key_branch(w, "source", p->branch, p->sha);
    key_branch(w, "destination", "main", NULL);
    json_key(w, "draft");
    json_write_bool(w, p->draft);
    fake_key_str(w, "updated_on", p->updated);
    key_link(w, url);
    if (whole) { // a list holds reviewers only when asked for
        json_key(w, "reviewers");
        json_begin_array(w);
        json_begin_object(w);
        fake_key_str(w, "nickname", p->reviewer);
        json_end_object(w);
        json_end_array(w);
    }
    json_end_object(w);
}

// A page of `total` items: [first, last), and whether a next one follows.
static bool page_of(Str path, int total, int *first, int *last) {
    long long per = fake_query_int(path, "pagelen", 10), page = fake_query_int(path, "page", 1);
    if (per < 1) per = 10;
    if (page < 1) page = 1;
    long long from = (page - 1) * per;
    *first = (int)MIN(from, (long long)total);
    *last = (int)MIN(from + per, (long long)total);
    return *last < total;
}

static void begin_page(JsonWriter *w, bool more) {
    json_begin_object(w);
    if (more) fake_key_str(w, "next", "https://api.bitbucket.org/2.0/next-page");
    json_key(w, "values");
    json_begin_array(w);
}

static void end_page(int fd, ByteBuf *b, JsonWriter *w) {
    json_end_array(w);
    json_end_object(w);
    fake_reply_json(fd, 200, b);
    array_free(b);
}

static void write_comment(JsonWriter *w, const Comment *c) {
    char url[128];
    snprintf(url, sizeof url, "https://bitbucket.org/acme/widgets/pull-requests/%d#comment-%lld",
             c->pull, c->id);
    json_begin_object(w);
    fake_key_str(w, "type", "pullrequest_comment");
    fake_key_int(w, "id", c->id);
    json_key(w, "content");
    json_begin_object(w);
    fake_key_str(w, "raw", c->body);
    json_end_object(w);
    key_user(w, "user", c->author);
    fake_key_str(w, "created_on", "2026-12-10T10:00:00.123456+00:00");
    json_key(w, "deleted");
    json_write_bool(w, c->deleted);
    json_key(w, "pending");
    json_write_bool(w, c->pending);
    key_link(w, url);
    if (c->parent) {
        json_key(w, "parent");
        json_begin_object(w);
        fake_key_int(w, "id", c->parent);
        json_end_object(w);
    }
    if (c->has_inline) {
        json_key(w, "inline");
        json_begin_object(w);
        fake_key_str(w, "path", c->path);
        json_key(w, "to");
        if (c->to)
            json_write_int(w, c->to);
        else
            json_write_null(w);
        json_key(w, "from");
        if (c->from)
            json_write_int(w, c->from);
        else
            json_write_null(w);
        json_key(w, "outdated");
        json_write_bool(w, c->outdated);
        json_end_object(w);
    }
    json_key(w, "resolution");
    if (c->resolved) {
        json_begin_object(w);
        fake_key_str(w, "type", "comment_resolution");
        key_user(w, "user", ME);
        json_end_object(w);
    } else {
        json_write_null(w);
    }
    json_end_object(w);
}

static void reply_error(int fd, int status, const char *message) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    fake_key_str(&w, "type", "error");
    json_key(&w, "error");
    json_begin_object(&w);
    fake_key_str(&w, "message", message);
    json_end_object(&w);
    json_end_object(&w);
    fake_reply_json(fd, status, &b);
    array_free(&b);
}

static Comment *find_comment(int pull, long long id) {
    for (int i = 0; i < g_comment_count; i++)
        if (g_comments[i].pull == pull && g_comments[i].id == id) return &g_comments[i];
    return NULL;
}

static void serve_comment_new(int fd, int pull, const JsonValue *req) {
    Str body = json_str(json_path(req, "content.raw"), S(""));
    long long parent = json_int(json_path(req, "parent.id"), 0);
    if (!body.len || str_eq(body, S("refuse")) || (parent && !find_comment(pull, parent))) {
        reply_error(fd, 400, "Bad request");
        return;
    }
    Comment *c = add(g_next_comment++, parent, pull, ME, body);
    const JsonValue *in = json_get(req, "inline");
    if (c && in) {
        Str path = json_str(json_get(in, "path"), S(""));
        c->has_inline = true;
        snprintf(c->path, sizeof c->path, "%.*s", STR_ARG(path));
        c->to = (int)json_int(json_get(in, "to"), 0);
        c->from = (int)json_int(json_get(in, "from"), 0);
    }
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    write_comment(&w, c);
    fake_reply_json(fd, 201, &b);
    array_free(&b);
}

static void verdict(int fd, const Pull *p, const char *what) {
    if (!strcmp(p->author, ME)) {
        reply_error(fd, 400, "You can't approve your own pull request.");
        return;
    }
    char one[48];
    snprintf(one, sizeof one, "%s %d;", what, p->id);
    strncat(g_verdicts, one, sizeof g_verdicts - strlen(g_verdicts) - 1);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    fake_key_str(&w, "type", "participant");
    key_user(&w, "user", ME);
    fake_key_str(&w, "role", "REVIEWER");
    json_key(&w, "approved");
    json_write_bool(&w, !strcmp(what, "approve"));
    json_end_object(&w);
    fake_reply_json(fd, 200, &b);
    array_free(&b);
}

static void serve_pull(const FakeRequest *r, const Pull *p, Str after) {
    int fd = r->fd;
    bool get = str_eq(r->method, S("GET")), post = str_eq(r->method, S("POST"));
    bool del = str_eq(r->method, S("DELETE"));
    if (get && !after.len) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        write_pull(&w, p, true);
        fake_reply_json(fd, 200, &b);
        array_free(&b);
    } else if (get && (str_eq(after, S("/comments")) || str_starts_with(after, S("/comments?")))) {
        Comment *of[MAX_COMMENTS];
        int n = 0;
        for (int i = 0; i < g_comment_count; i++)
            if (g_comments[i].pull == p->id) of[n++] = &g_comments[i];
        int first, last;
        bool more = page_of(after, n, &first, &last);
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        begin_page(&w, more);
        for (int i = first; i < last; i++) write_comment(&w, of[i]);
        end_page(fd, &b, &w);
    } else if (post && str_eq(after, S("/comments"))) {
        serve_comment_new(fd, p->id, r->json);
    } else if (str_starts_with(after, S("/comments/"))) {
        Str tail;
        Comment *c = find_comment(p->id, fake_leading_number(str_sub(after, 10, after.len), &tail));
        if (!c) {
            reply_error(fd, 404, "Comment not found");
        } else if (str_eq(tail, S("/resolve")) && (post || del)) {
            if (post && c->resolved) {
                reply_error(fd, 409, "Comment already resolved");
                return;
            }
            c->resolved = post;
            fake_reply(fd, post ? 200 : 204, "application/json",
                       post ? S("{\"type\":\"comment_resolution\"}") : S(""), NULL);
        } else if (del && !tail.len) {
            c->deleted = true;
            fake_reply(fd, 204, "application/json", S(""), NULL);
        } else {
            reply_error(fd, 404, "Not found");
        }
    } else if (post && str_eq(after, S("/approve"))) {
        verdict(fd, p, "approve");
    } else if (post && str_eq(after, S("/request-changes"))) {
        verdict(fd, p, "request-changes");
    } else {
        reply_error(fd, 404, "Not found");
    }
}

static void serve_repo(const FakeRequest *r, Str rest) {
    int fd = r->fd;
    bool get = str_eq(r->method, S("GET"));
    Str after;
    if (get && str_starts_with(rest, S("pullrequests?"))) {
        int first, last;
        bool more = page_of(rest, ARRAY_LEN(k_pulls), &first, &last);
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        begin_page(&w, more);
        bool reviewers = str_find(rest, S("fields=%2Bvalues.reviewers")) != STR_NPOS;
        for (int i = first; i < last; i++) write_pull(&w, &k_pulls[i], reviewers);
        end_page(fd, &b, &w);
    } else if (str_starts_with(rest, S("pullrequests/"))) {
        const Pull *p = find_pull(fake_leading_number(str_sub(rest, 13, rest.len), &after));
        if (p)
            serve_pull(r, p, after);
        else
            reply_error(fd, 404, "Pull request not found");
    } else if (get && str_starts_with(rest, S("commit/"))) {
        Str tail = str_sub(rest, 7, rest.len);
        usize slash = str_find_char(tail, '/');
        Str sha = str_sub(tail, 0, MIN(slash, tail.len)), what = str_sub(tail, sha.len, tail.len);
        const Pull *p = NULL;
        for (usize i = 0; i < ARRAY_LEN(k_pulls) && !p; i++)
            if (sha.len && str_starts_with(str_from_cstr(k_pulls[i].sha), sha)) p = &k_pulls[i];
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        if (!p) {
            reply_error(fd, 404, "Commit not found");
        } else if (!what.len) {
            json_begin_object(&w);
            fake_key_str(&w, "hash", p->sha);
            json_end_object(&w);
            fake_reply_json(fd, 200, &b);
        } else if (str_starts_with(what, S("/statuses"))) {
            bool mine = p->id == 15;
            begin_page(&w, false);
            for (int i = 0; mine && i < 2; i++) {
                json_begin_object(&w);
                fake_key_str(&w, "key", i ? "lint" : "{0000-0015}");
                fake_key_str(&w, "name", i ? "lint" : "Pipeline #7 for fix-handshake");
                fake_key_str(&w, "state", i ? "SUCCESSFUL" : "FAILED");
                fake_key_str(&w, "url",
                             i ? "https://ci.example.com/lint/1"
                               : "https://bitbucket.org/acme/widgets/pipelines/results/7");
                fake_key_str(&w, "created_on", "2026-12-10T10:15:00+00:00");
                fake_key_str(&w, "updated_on", "2026-12-10T10:16:11+00:00");
                json_end_object(&w);
            }
            end_page(fd, &b, &w);
            return;
        } else {
            reply_error(fd, 404, "Not found");
        }
        array_free(&b);
    } else if (get && str_starts_with(rest, S("pipelines?"))) {
        bool found = str_eq(fake_query_str(rest, "target.commit.hash"), S(SHA_15));
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        begin_page(&w, false);
        if (found) {
            json_begin_object(&w);
            fake_key_str(&w, "uuid", PIPELINE);
            fake_key_int(&w, "build_number", 7);
            json_end_object(&w);
        }
        end_page(fd, &b, &w);
    } else if (get && str_starts_with(rest, S("pipelines/" PIPELINE_URL "/steps"))) {
        Str tail = str_sub(rest, strlen("pipelines/" PIPELINE_URL "/steps"), rest.len);
        if (str_starts_with(tail, S("/"))) {
            const Step *s = NULL;
            for (usize i = 0; i < ARRAY_LEN(g_steps) && !s; i++)
                if (str_eq(tail, str_fmt(r->arena, "/%s/log", g_steps[i].url_uuid)))
                    s = &g_steps[i];
            if (!s) {
                reply_error(fd, 404, "Step not found");
                return;
            }
            char extra[160];
            snprintf(extra, sizeof extra, "Location: http://127.0.0.1:%d/blob/%s\r\n", fake_port(),
                     s->name);
            fake_reply(fd, 307, "text/plain", S(""), extra);
            return;
        }
        int first, last;
        bool more = page_of(tail, ARRAY_LEN(g_steps), &first, &last);
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        begin_page(&w, more);
        for (int i = first; i < last; i++) {
            json_begin_object(&w);
            fake_key_str(&w, "uuid", g_steps[i].uuid);
            fake_key_str(&w, "name", g_steps[i].name);
            json_key(&w, "state");
            json_begin_object(&w);
            fake_key_str(&w, "name", g_steps[i].state);
            json_key(&w, "result");
            json_begin_object(&w);
            fake_key_str(&w, "name", g_steps[i].result);
            json_end_object(&w);
            json_end_object(&w);
            fake_key_str(&w, "started_on", "2026-12-10T10:15:00.000Z");
            fake_key_str(&w, "completed_on", "2026-12-10T10:16:11.000Z");
            json_end_object(&w);
        }
        end_page(fd, &b, &w);
    } else {
        reply_error(fd, 404, "Not found");
    }
}

static void handle(const FakeRequest *r) {
    Str path = r->path;
    if (str_starts_with(path, S("/blob/"))) {
        // Where a log is kept: the address is the permission, and no token may come.
        bool test = str_eq(path, S("/blob/test"));
        fake_reply(r->fd, r->token.len ? 400 : 200, "text/plain",
                   r->token.len ? S("a token was sent")
                   : test       ? str_from_cstr(k_log)
                                : S("+ make\nbuilt\n"),
                   NULL);
    } else if (!r->token.len || str_eq(r->token, S("expired"))) {
        reply_error(r->fd, 401, "Unauthorized");
    } else if (str_eq(path, S("/user"))) {
        fake_reply(r->fd, 200, "application/json",
                   S("{\"type\":\"user\",\"nickname\":\"" ME "\",\"display_name\":\"Ada\"}"), NULL);
    } else if (str_eq(path, S("/verdicts"))) {
        fake_reply(r->fd, 200, "text/plain", str_from_cstr(g_verdicts), NULL);
    } else if (str_starts_with(path, S("/repositories/acme/widgets/"))) {
        serve_repo(r, str_sub(path, 27, path.len));
    } else {
        reply_error(r->fd, 404, "Repository not found");
    }
}

int main(int argc, char **argv) {
    seed();
    return fake_serve(argc, argv, "fake_bitbucket", handle);
}
