// A scripted GitLab for the tests: its REST API, v4, for one project, acme/widgets (also as
// acme/team/widgets, a project in a subgroup), as seen by "ada". See fake_serve.h for how it is
// run and what it writes down.
//
// What it holds:
//   merge requests  !12 "Add a relay timeout" by ada (relay-timeout), pipeline 3002 passed
//                   !15 "Fix the session handshake" by grace (fix-handshake), review asked of
//                       ada; pipeline 3001: jobs 9101-9105 passed, 9106 "test (ubuntu, clang)"
//                       failed, 9107 "docs" manual and allowed to fail
//                   !17 "Rework the operation codec" by linus (codec-rework), a draft, review
//                       asked of grace; pipeline 3003: 9201 running, 9202 pending
//   discussions of !15  d1: 501 by ada on src/collab/session.c:88, answered by 502 (grace):
//                           resolved
//                       d2: 503 by linus on src/collab/session.c:120-124, answered by 505 (ada)
//                       d3: 504 by ada on the old src/collab/net.c:40
//                       d4: 506 by grace on tests/test_collab.c:214 of an older head: outdated
//                       d5: 801 by linus on no line; d6: a note of the service's own
//   diffs of !15    as the fixture tests/app/fixtures/hosting.pulls/15 changes the project
//   job logs        /jobs/ID/trace, with GitLab's section markers; 9106 names
//                   tests/test_collab.c:214
//
// Notes, replies, resolved discussions, draft notes published, approvals and retried jobs
// change what it answers afterwards. Requests need a token: none is 401, "expired" is 401.
// Approving one's own merge request (!12) is 401. A draft note whose body is "refuse" is 400.
#include "fake_serve.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ME "ada"
#define SHA_12 "a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1"
#define SHA_15 "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2"
#define SHA_17 "c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3"
#define SHA_OLD "d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4d4"
#define BASE_SHA "e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5"
#define MAX_NOTES 512
#define MAX_DISCUSSIONS 128
#define MAX_DRAFTS 64

typedef struct Merge {
    int iid;
    const char *title, *author, *branch, *sha, *body, *updated, *reviewer;
    bool draft;
    long long pipeline;
} Merge;

static const Merge k_merges[] = {
    {15, "Fix the session handshake", "grace", "fix-handshake", SHA_15,
     "The guest sent its hello before the relay had answered.\n\nFixes the race in "
     "`session_open`.",
     "2026-12-10T09:30:00Z", ME, false, 3001},
    {12, "Add a relay timeout", ME, "relay-timeout", SHA_12,
     "Gives up on a relay that does not answer.", "2026-12-09T16:05:00Z", "linus", false, 3002},
    {17, "Rework the operation codec", "linus", "codec-rework", SHA_17,
     "Not ready: the decoder still copies.", "2026-12-08T11:00:00Z", "grace", true, 3003},
};

typedef struct Job {
    long long id, pipeline;
    const char *name, *status;
    bool allow_failure;
} Job;

static Job g_jobs[] = {
    {9001, 3002, "build", "success", false},
    {9002, 3002, "test", "success", false},
    {9101, 3001, "build", "success", false},
    {9102, 3001, "format", "success", false},
    {9103, 3001, "test (macos)", "success", false},
    {9104, 3001, "fuzz", "success", false},
    {9105, 3001, "converge", "success", false},
    {9106, 3001, "test (ubuntu, clang)", "failed", false},
    {9107, 3001, "docs", "manual", true},
    {9201, 3003, "build", "running", false},
    {9202, 3003, "test", "pending", false},
};

typedef struct Note {
    long long id;
    int discussion;
    char author[32];
    char *body;
    bool system;
    // Its place in a diff; path empty for a note on no line.
    char path[128], old_path[128], head[48];
    int new_line, old_line, start_new;
} Note;

typedef struct Discussion {
    char id[48];
    int iid;
    bool individual, resolved;
} Discussion;

typedef struct Draft {
    long long id;
    int iid;
    char *body;
    Note place; // path empty for one on no line
} Draft;

static Note g_notes[MAX_NOTES];
static int g_note_count;
static Discussion g_discussions[MAX_DISCUSSIONS];
static int g_discussion_count;
static Draft g_drafts[MAX_DRAFTS];
static int g_draft_count;
static long long g_next_note = 901, g_next_draft = 7001;

static const char k_trace[] =
    "\x1b[0KRunning with gitlab-runner 17.5.0\n"
    "\x1b[0Ksection_start:1765358102:step_script\r\x1b[0K\x1b[0K\x1b[36;1mExecuting "
    "\"step_script\" "
    "stage of the job script\x1b[0;m\n"
    "$ make test\n"
    "[1/3] Building C object src/collab/session.c.o\n"
    "src/collab/session.c:88:14: warning: unused variable 'left' [-Wunused-variable]\n"
    "\x1b[31mFAILED\x1b[0m collab_session_reopens\n"
    "tests/test_collab.c:214: CHECK failed: session_state(s) == SESSION_OPEN\n"
    "412 passed, 2 failed\n"
    "section_end:1765358170:step_script\r\x1b[0K\x1b[31;1mERROR: Job failed: exit code 1\x1b[0;m\n";

// The diffs of !15, as the fixture's pull request changes the project.
static const struct {
    const char *path, *diff;
} k_diffs[] = {
    {"tests/test_collab.c",
     "@@ -211,7 +211,7 @@\n \n TEST(collab_case_53) {\n     CHECK_EQ(session_step(53), "
     "53);\n-}\n+    CHECK_EQ(session_handshake(3), 1);\n \n "
     "TEST(collab_case_54) {\n     CHECK_EQ(session_step(54), 54);\n"},
    {"src/collab/session.c",
     "@@ -85,7 +85,7 @@\n     s->state = 17;\n     return net_send(s->net, 17);\n }\n-    int "
     "left = s->state; // never read\n+    int left = s->state; // waits for the peer\n static int "
     "session_step_18(Session *s) {\n     s->state = 18;\n     return net_send(s->net, 18);\n@@ "
     "-117,9 +117,9 @@\n }\n \n static int session_step_24(Session *s) {\n-    s->state = 24;\n-  "
     "  return net_send(s->net, 24);\n-}\n+    s->state = HANDSHAKE + 24;\n+    return "
     "net_send_checked(s->net, 24);\n+    session_handshake_done(s);\n \n static int "
     "session_step_25(Session *s) {\n     s->state = 25;\n"},
    {"src/collab/net.c",
     "@@ -37,7 +37,7 @@\n     return n->fd + 9;\n }\n \n-int net_frame_10(Net *n) "
     "{\n+    return net_checked(n);\n     return n->fd + 10;\n }\n"},
};

static int add_discussion(const char *id, int iid, bool individual, bool resolved) {
    Discussion *d = &g_discussions[g_discussion_count];
    *d = (Discussion){.iid = iid, .individual = individual, .resolved = resolved};
    snprintf(d->id, sizeof d->id, "%s", id);
    return g_discussion_count++;
}

static Note *add_note(long long id, int discussion, const char *author, Str body) {
    if (g_note_count == MAX_NOTES) return NULL;
    Note *n = &g_notes[g_note_count++];
    *n = (Note){.id = id, .discussion = discussion};
    snprintf(n->author, sizeof n->author, "%s", author);
    n->body = fake_strdup(body);
    return n;
}

static void place(Note *n, const char *path, const char *head, int new_line, int old_line,
                  int start_new) {
    snprintf(n->path, sizeof n->path, "%s", path);
    snprintf(n->old_path, sizeof n->old_path, "%s", path);
    snprintf(n->head, sizeof n->head, "%s", head);
    n->new_line = new_line;
    n->old_line = old_line;
    n->start_new = start_new;
}

static void seed(void) {
    int d1 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1", 15, false, true);
    place(add_note(501, d1, ME, S("`left` is never read.")), "src/collab/session.c", SHA_15, 88, 0,
          0);
    place(add_note(502, d1, "grace", S("Removed.")), "src/collab/session.c", SHA_15, 88, 0, 0);
    int d2 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa2", 15, false, false);
    place(add_note(503, d2, "linus",
                   S("Should this loop give up after the timeout?\n\nIt spins while the relay "
                     "is away.")),
          "src/collab/session.c", SHA_15, 124, 0, 120);
    place(add_note(505, d2, ME, S("I think so too.")), "src/collab/session.c", SHA_15, 124, 0, 120);
    int d3 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa3", 15, false, false);
    place(add_note(504, d3, ME, S("Why was this check dropped?")), "src/collab/net.c", SHA_15, 0,
          40, 0);
    int d4 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa4", 15, false, false);
    place(add_note(506, d4, "grace", S("This test was flaky.")), "tests/test_collab.c", SHA_OLD,
          214, 0, 0);
    int d5 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa5", 15, true, false);
    add_note(801, d5, "linus", S("Can this wait for the release?"));
    int d6 = add_discussion("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa6", 15, true, false);
    add_note(802, d6, "grace", S("added 1 commit"))->system = true;
}

// --- what is served -------------------------------------------------------------------

static const Merge *find_merge(long long iid) {
    for (usize i = 0; i < ARRAY_LEN(k_merges); i++)
        if (k_merges[i].iid == iid) return &k_merges[i];
    return NULL;
}

static void key_user(JsonWriter *w, const char *key, const char *username) {
    json_key(w, key);
    json_begin_object(w);
    fake_key_str(w, "username", username);
    fake_key_str(w, "name", username);
    json_end_object(w);
}

static void write_merge(JsonWriter *w, const Merge *m, bool whole) {
    char url[128];
    snprintf(url, sizeof url, "https://example.com/acme/widgets/-/merge_requests/%d", m->iid);
    json_begin_object(w);
    fake_key_int(w, "id", 100000 + m->iid);
    fake_key_int(w, "iid", m->iid);
    fake_key_str(w, "title", m->title);
    fake_key_str(w, "description", m->body);
    fake_key_str(w, "state", "opened");
    key_user(w, "author", m->author);
    fake_key_str(w, "source_branch", m->branch);
    fake_key_str(w, "target_branch", "main");
    fake_key_str(w, "sha", m->sha);
    fake_key_str(w, "web_url", url);
    json_key(w, "draft");
    json_write_bool(w, m->draft);
    fake_key_str(w, "updated_at", m->updated);
    json_key(w, "reviewers");
    json_begin_array(w);
    json_begin_object(w);
    fake_key_str(w, "username", m->reviewer);
    json_end_object(w);
    json_end_array(w);
    if (whole) {
        json_key(w, "diff_refs");
        json_begin_object(w);
        fake_key_str(w, "base_sha", BASE_SHA);
        fake_key_str(w, "start_sha", BASE_SHA);
        fake_key_str(w, "head_sha", m->sha);
        json_end_object(w);
    }
    json_end_object(w);
}

static void page_of(Str path, int total, int *first, int *last) {
    long long per = fake_query_int(path, "per_page", 20), page = fake_query_int(path, "page", 1);
    if (per < 1) per = 20;
    if (page < 1) page = 1;
    long long from = (page - 1) * per;
    *first = (int)MIN(from, (long long)total);
    *last = (int)MIN(from + per, (long long)total);
}

static void serve_merges(int fd, Str path) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    int first, last;
    page_of(path, ARRAY_LEN(k_merges), &first, &last);
    json_begin_array(&w);
    for (int i = first; i < last; i++) write_merge(&w, &k_merges[i], false);
    json_end_array(&w);
    fake_reply_json(fd, 200, &b);
    array_free(&b);
}

static void write_note(JsonWriter *w, const Note *n) {
    json_begin_object(w);
    fake_key_int(w, "id", n->id);
    fake_key_str(w, "type", n->path[0] ? "DiffNote" : NULL);
    fake_key_str(w, "body", n->body);
    key_user(w, "author", n->author);
    fake_key_str(w, "created_at", "2026-12-10T10:00:00Z");
    json_key(w, "system");
    json_write_bool(w, n->system);
    const Discussion *d = &g_discussions[n->discussion];
    json_key(w, "resolvable");
    json_write_bool(w, !d->individual);
    json_key(w, "resolved");
    json_write_bool(w, d->resolved);
    if (n->path[0]) {
        json_key(w, "position");
        json_begin_object(w);
        fake_key_str(w, "base_sha", BASE_SHA);
        fake_key_str(w, "start_sha", BASE_SHA);
        fake_key_str(w, "head_sha", n->head);
        fake_key_str(w, "position_type", "text");
        fake_key_str(w, "old_path", n->old_path);
        fake_key_str(w, "new_path", n->path);
        json_key(w, "new_line");
        if (n->new_line)
            json_write_int(w, n->new_line);
        else
            json_write_null(w);
        json_key(w, "old_line");
        if (n->old_line)
            json_write_int(w, n->old_line);
        else
            json_write_null(w);
        if (n->start_new) {
            json_key(w, "line_range");
            json_begin_object(w);
            json_key(w, "start");
            json_begin_object(w);
            fake_key_int(w, "new_line", n->start_new);
            json_end_object(w);
            json_key(w, "end");
            json_begin_object(w);
            fake_key_int(w, "new_line", n->new_line);
            json_end_object(w);
            json_end_object(w);
        }
        json_end_object(w);
    }
    json_end_object(w);
}

static void serve_discussions(int fd, int iid, Str path) {
    int of[MAX_DISCUSSIONS], n = 0;
    for (int i = 0; i < g_discussion_count; i++)
        if (g_discussions[i].iid == iid) of[n++] = i;
    int first, last;
    page_of(path, n, &first, &last);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_array(&w);
    for (int i = first; i < last; i++) {
        const Discussion *d = &g_discussions[of[i]];
        json_begin_object(&w);
        fake_key_str(&w, "id", d->id);
        json_key(&w, "individual_note");
        json_write_bool(&w, d->individual);
        json_key(&w, "notes");
        json_begin_array(&w);
        for (int k = 0; k < g_note_count; k++)
            if (g_notes[k].discussion == of[i]) write_note(&w, &g_notes[k]);
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    fake_reply_json(fd, 200, &b);
    array_free(&b);
}

static int find_discussion(int iid, Str id) {
    for (int i = 0; i < g_discussion_count; i++)
        if (g_discussions[i].iid == iid && str_eq(str_from_cstr(g_discussions[i].id), id)) return i;
    return -1;
}

static void reply_note(int fd, int status, const Note *n) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    write_note(&w, n);
    fake_reply_json(fd, status, &b);
    array_free(&b);
}

static Str body_field(const JsonValue *req, const char *key) {
    return json_str(json_get(req, key), S(""));
}

static int new_discussion(int iid, bool individual) {
    char id[48];
    snprintf(id, sizeof id, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb%04d", g_discussion_count);
    return add_discussion(id, iid, individual, false);
}

static void serve_draft(int fd, int iid, const JsonValue *req) {
    Str body = body_field(req, "note");
    if (!body.len || g_draft_count == MAX_DRAFTS) {
        fake_reply_message(fd, 400, "400 Bad request - note is missing");
        return;
    }
    if (str_eq(body, S("refuse"))) {
        fake_reply_message(fd, 400, "400 Bad request - Note {:line_code=>[\"can't be blank\"]}");
        return;
    }
    const JsonValue *pos = json_get(req, "position");
    Draft *d = &g_drafts[g_draft_count++];
    *d = (Draft){.id = g_next_draft++, .iid = iid, .body = fake_strdup(body)};
    if (pos) {
        Str path = body_field(pos, "new_path"), head = body_field(pos, "head_sha");
        bool refs = str_eq(body_field(pos, "base_sha"), S(BASE_SHA)) &&
                    str_eq(body_field(pos, "start_sha"), S(BASE_SHA)) && str_eq(head, S(SHA_15)) &&
                    str_eq(body_field(pos, "position_type"), S("text"));
        if (!refs || !path.len) {
            g_draft_count--;
            fake_reply_message(fd, 400, "400 Bad request - position is not one of this diff");
            return;
        }
        Note *n = &d->place;
        snprintf(n->path, sizeof n->path, "%.*s", STR_ARG(path));
        snprintf(n->old_path, sizeof n->old_path, "%.*s", STR_ARG(body_field(pos, "old_path")));
        snprintf(n->head, sizeof n->head, "%.*s", STR_ARG(head));
        n->new_line = (int)json_int(json_get(pos, "new_line"), 0);
        n->old_line = (int)json_int(json_get(pos, "old_line"), 0);
        n->start_new = (int)json_int(json_path(pos, "line_range.start.new_line"), 0);
    }
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    fake_key_int(&w, "id", d->id);
    fake_key_str(&w, "note", d->body);
    json_end_object(&w);
    fake_reply_json(fd, 201, &b);
    array_free(&b);
}

static void publish(int fd, int iid) {
    int kept = 0;
    for (int i = 0; i < g_draft_count; i++) {
        Draft *d = &g_drafts[i];
        if (d->iid != iid) {
            g_drafts[kept++] = *d;
            continue;
        }
        int disc = new_discussion(iid, !d->place.path[0]);
        Note *n = add_note(g_next_note++, disc, ME, str_from_cstr(d->body));
        if (n && d->place.path[0]) {
            Note keep = *n;
            *n = d->place;
            n->id = keep.id, n->discussion = keep.discussion, n->body = keep.body;
            snprintf(n->author, sizeof n->author, "%s", ME);
        }
        free(d->body);
    }
    g_draft_count = kept;
    fake_reply(fd, 204, "application/json", S(""), NULL);
}

static void delete_draft(int fd, int iid, long long id) {
    for (int i = 0; i < g_draft_count; i++) {
        if (g_drafts[i].iid != iid || g_drafts[i].id != id) continue;
        free(g_drafts[i].body);
        g_drafts[i] = g_drafts[--g_draft_count];
        fake_reply(fd, 204, "application/json", S(""), NULL);
        return;
    }
    fake_reply_message(fd, 404, "404 Not found");
}

static void serve_merge(const FakeRequest *r, const Merge *m, Str after) {
    bool get = str_eq(r->method, S("GET")), post = str_eq(r->method, S("POST"));
    int fd = r->fd;
    if (get && !after.len) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        write_merge(&w, m, true);
        fake_reply_json(fd, 200, &b);
        array_free(&b);
    } else if (get &&
               (str_eq(after, S("/discussions")) || str_starts_with(after, S("/discussions?")))) {
        serve_discussions(fd, m->iid, after);
    } else if (str_starts_with(after, S("/discussions/"))) {
        Str rest = str_sub(after, 13, after.len);
        usize end = 0;
        while (end < rest.len && rest.ptr[end] != '/' && rest.ptr[end] != '?') end++;
        int d = find_discussion(m->iid, str_sub(rest, 0, end));
        Str tail = str_sub(rest, end, rest.len);
        if (d < 0) {
            fake_reply_message(fd, 404, "404 Discussion Not Found");
        } else if (str_eq(r->method, S("PUT")) && str_starts_with(tail, S("?resolved="))) {
            g_discussions[d].resolved = str_eq(tail, S("?resolved=true"));
            fake_reply(fd, 200, "application/json", S("{}"), NULL);
        } else if (post && str_eq(tail, S("/notes")) && body_field(r->json, "body").len) {
            Note *n = add_note(g_next_note++, d, ME, body_field(r->json, "body"));
            const Note *first = NULL;
            for (int k = 0; k < g_note_count && !first; k++)
                if (g_notes[k].discussion == d) first = &g_notes[k];
            if (first && first != n) {
                snprintf(n->path, sizeof n->path, "%s", first->path);
                snprintf(n->old_path, sizeof n->old_path, "%s", first->old_path);
                snprintf(n->head, sizeof n->head, "%s", first->head);
                n->new_line = first->new_line, n->old_line = first->old_line;
            }
            reply_note(fd, 201, n);
        } else {
            fake_reply_message(fd, 404, "404 Not found");
        }
    } else if (post && str_eq(after, S("/notes")) && body_field(r->json, "body").len) {
        reply_note(
            fd, 201,
            add_note(g_next_note++, new_discussion(m->iid, true), ME, body_field(r->json, "body")));
    } else if (get && str_starts_with(after, S("/diffs"))) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        int first, last;
        page_of(after, m->iid == 15 ? ARRAY_LEN(k_diffs) : 0, &first, &last);
        json_begin_array(&w);
        for (int i = first; i < last; i++) {
            json_begin_object(&w);
            fake_key_str(&w, "old_path", k_diffs[i].path);
            fake_key_str(&w, "new_path", k_diffs[i].path);
            fake_key_str(&w, "diff", k_diffs[i].diff);
            json_end_object(&w);
        }
        json_end_array(&w);
        fake_reply_json(fd, 200, &b);
        array_free(&b);
    } else if (post && str_eq(after, S("/draft_notes")) && r->json) {
        serve_draft(fd, m->iid, r->json);
    } else if (post && str_eq(after, S("/draft_notes/bulk_publish"))) {
        publish(fd, m->iid);
    } else if (str_eq(r->method, S("DELETE")) && str_starts_with(after, S("/draft_notes/"))) {
        Str rest;
        delete_draft(fd, m->iid, fake_leading_number(str_sub(after, 13, after.len), &rest));
    } else if (post && str_eq(after, S("/approve"))) {
        if (!strcmp(m->author, ME))
            fake_reply_message(fd, 401, "401 Unauthorized");
        else if (!str_eq(body_field(r->json, "sha"), str_from_cstr(m->sha)))
            fake_reply_message(fd, 409, "SHA does not match HEAD of source branch");
        else
            fake_reply(fd, 201, "application/json", S("{\"approved\":true}"), NULL);
    } else {
        fake_reply_message(fd, 404, "404 Not found");
    }
}

static void write_job(JsonWriter *w, const Job *j) {
    char url[96];
    snprintf(url, sizeof url, "https://example.com/acme/widgets/-/jobs/%lld", j->id);
    bool done = strcmp(j->status, "running") && strcmp(j->status, "pending");
    json_begin_object(w);
    fake_key_int(w, "id", j->id);
    fake_key_str(w, "name", j->name);
    fake_key_str(w, "stage", "test");
    fake_key_str(w, "status", j->status);
    json_key(w, "allow_failure");
    json_write_bool(w, j->allow_failure);
    fake_key_str(w, "started_at", strcmp(j->status, "pending") ? "2026-12-10T10:15:00Z" : NULL);
    fake_key_str(w, "finished_at", done ? "2026-12-10T10:16:11Z" : NULL);
    fake_key_str(w, "web_url", url);
    json_end_object(w);
}

static Job *find_job(long long id) {
    for (usize i = 0; i < ARRAY_LEN(g_jobs); i++)
        if (g_jobs[i].id == id) return &g_jobs[i];
    return NULL;
}

static void serve_project(const FakeRequest *r, Str rest) {
    int fd = r->fd;
    bool get = str_eq(r->method, S("GET")), post = str_eq(r->method, S("POST"));
    Str after;
    if (get && str_starts_with(rest, S("merge_requests?"))) {
        serve_merges(fd, rest);
    } else if (str_starts_with(rest, S("merge_requests/"))) {
        const Merge *m = find_merge(fake_leading_number(str_sub(rest, 15, rest.len), &after));
        if (m)
            serve_merge(r, m, after);
        else
            fake_reply_message(fd, 404, "404 Not found");
    } else if (get && str_starts_with(rest, S("pipelines?"))) {
        Str sha = fake_query_str(rest, "sha");
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_begin_array(&w);
        for (usize i = 0; i < ARRAY_LEN(k_merges); i++) {
            if (!str_eq(sha, str_from_cstr(k_merges[i].sha))) continue;
            json_begin_object(&w);
            fake_key_int(&w, "id", k_merges[i].pipeline);
            fake_key_str(&w, "sha", k_merges[i].sha);
            json_end_object(&w);
        }
        json_end_array(&w);
        fake_reply_json(fd, 200, &b);
        array_free(&b);
    } else if (get && str_starts_with(rest, S("pipelines/"))) {
        long long pipeline = fake_leading_number(str_sub(rest, 10, rest.len), &after);
        Job *of[ARRAY_LEN(g_jobs)];
        int n = 0;
        for (usize i = 0; i < ARRAY_LEN(g_jobs); i++)
            if (g_jobs[i].pipeline == pipeline) of[n++] = &g_jobs[i];
        int first, last;
        page_of(after, n, &first, &last);
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_begin_array(&w);
        for (int i = first; i < last; i++) write_job(&w, of[i]);
        json_end_array(&w);
        fake_reply_json(fd, 200, &b);
        array_free(&b);
    } else if (str_starts_with(rest, S("jobs/"))) {
        Job *j = find_job(fake_leading_number(str_sub(rest, 5, rest.len), &after));
        if (!j) {
            fake_reply_message(fd, 404, "404 Not found");
        } else if (get && str_eq(after, S("/trace"))) {
            fake_reply(fd, 200, "text/plain", str_from_cstr(k_trace), NULL);
        } else if (post && str_eq(after, S("/retry"))) {
            j->status = "pending";
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            write_job(&w, j);
            fake_reply_json(fd, 201, &b);
            array_free(&b);
        } else {
            fake_reply_message(fd, 404, "404 Not found");
        }
    } else {
        fake_reply_message(fd, 404, "404 Not found");
    }
}

static void handle(const FakeRequest *r) {
    Str path = r->path;
    if (!r->token.len || str_eq(r->token, S("expired"))) {
        fake_reply_message(r->fd, 401, "401 Unauthorized");
    } else if (str_eq(path, S("/user"))) {
        fake_reply(r->fd, 200, "application/json",
                   S("{\"id\":1,\"username\":\"" ME "\",\"name\":\"Ada\"}"), NULL);
    } else if (str_starts_with(path, S("/projects/acme%2Fwidgets/"))) {
        serve_project(r, str_sub(path, 25, path.len));
    } else if (str_starts_with(path, S("/projects/acme%2Fteam%2Fwidgets/"))) {
        serve_project(r, str_sub(path, 32, path.len));
    } else {
        fake_reply_message(r->fd, 404, "404 Project Not Found");
    }
}

int main(int argc, char **argv) {
    seed();
    return fake_serve(argc, argv, "fake_gitlab", handle);
}
