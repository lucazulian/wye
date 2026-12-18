// A scripted hosting service for the tests: an HTTP server on 127.0.0.1 that answers as
// GitHub's REST and GraphQL APIs do, for one repository, acme/widgets, as seen by "ada".
//
//   fake_github [--log PATH] [--port-file PATH] [--stay]
//
// It prints "PORT n" and serves until its stdin closes (--stay: until killed). Every request
// is appended to the --log file as one line,
//
//   METHOD PATH auth=yes|no BODY
//
// where auth says whether an Authorization header came; its value is never written.
//
// What it holds:
//   pull requests  #12 "Add a relay timeout" by ada (relay-timeout), two checks passed
//                  #15 "Fix the session handshake" by grace (fix-handshake), review asked of
//                      ada; checks 9101-9105 passed, 9106 "test (ubuntu, clang)" failed
//                  #17 "Rework the operation codec" by linus (codec-rework), a draft, review
//                      asked of grace; checks 9201 running, 9202 queued
//   conversation of #15  801 by linus; a new comment is by ada, numbered from 901
//   comments of #15  501 by ada on src/collab/session.c:88, answered by 502 (grace): resolved,
//                        thread PRRT_resolved1
//                    503 by linus on src/collab/session.c:120-124, answered by 505 (ada):
//                        open, thread PRRT_open1
//                    504 by ada on the old src/collab/net.c:40 (LEFT): open, thread PRRT_open2
//   files of #15   src/collab/session.c viewed, src/collab/net.c not, tests/test_collab.c
//                  dismissed
//   job logs       /actions/jobs/ID/logs redirects to /blob/ID; 9106 names
//                  tests/test_collab.c:214; 9199 is larger than a client keeps
//
// Replies, reviews with inline comments, resolved threads, viewed marks and re-run jobs change
// what it answers afterwards. Requests need a token: none is 401, the token "expired" is 401
// "Bad credentials". Approving one's own pull request (#12) is 422.
//
// For the update check (net/update), which sends no token: the repository wye/newer has the
// release v99.1.0, with six notes, and six commits on main past any commit; wye/current has the
// release v0.0.1 and no commit past any; wye/broken answers JSON cut short. Any other is 404.
//
// For the client's failures: acme/broken answers JSON cut short, acme/slow answers after three
// seconds, acme/echo answers 403 with the token in the message, acme/scalar answers a number.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define ME "ada"
#define SHA_12 "a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1"
#define SHA_15 "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2"
#define SHA_17 "c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3"
#define BIG_JOB 9199
#define MAX_COMMENTS 512
#define MAX_THREADS 256

typedef struct Pull {
    int number;
    const char *title, *author, *head, *sha, *node, *body, *updated, *reviewer;
    bool draft;
} Pull;

static const Pull k_pulls[] = {
    {15, "Fix the session handshake", "grace", "fix-handshake", SHA_15, "PR_node15",
     "The guest sent its hello before the relay had answered.\n\nFixes the race in "
     "`session_open`.",
     "2026-12-10T09:30:00Z", ME, false},
    {12, "Add a relay timeout", ME, "relay-timeout", SHA_12, "PR_node12",
     "Gives up on a relay that does not answer.", "2026-12-09T16:05:00Z", "linus", false},
    {17, "Rework the operation codec", "linus", "codec-rework", SHA_17, "PR_node17",
     "Not ready: the decoder still copies.", "2026-12-08T11:00:00Z", "grace", true},
};

typedef struct Check {
    long long id;
    const char *sha, *name, *status, *conclusion; // conclusion NULL while not completed
} Check;

static Check g_checks[] = {
    {9001, SHA_12, "build", "completed", "success"},
    {9002, SHA_12, "test", "completed", "success"},
    {9101, SHA_15, "build", "completed", "success"},
    {9102, SHA_15, "format", "completed", "success"},
    {9103, SHA_15, "test (macos)", "completed", "success"},
    {9104, SHA_15, "fuzz", "completed", "success"},
    {9105, SHA_15, "converge", "completed", "success"},
    {9106, SHA_15, "test (ubuntu, clang)", "completed", "failure"},
    {9201, SHA_17, "build", "in_progress", NULL},
    {9202, SHA_17, "test", "queued", NULL},
};

typedef struct Comment {
    long long id, reply_to;
    int pull, line, start_line;
    bool left;
    char path[128], author[32], commit[80];
    char *body;
} Comment;

// A comment on a pull request itself, on no line.
typedef struct Note {
    long long id;
    int pull;
    char author[32];
    char *body;
} Note;

#define MAX_NOTES 64

typedef struct Thread {
    char node[40];
    long long first;
    int pull;
    bool resolved;
} Thread;

typedef struct File {
    int pull;
    const char *path;
    const char *state;
} File;

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static Comment g_comments[MAX_COMMENTS];
static int g_comment_count;
static Thread g_threads[MAX_THREADS];
static int g_thread_count;
static File g_files[] = {
    {15, "src/collab/session.c", "VIEWED"},
    {15, "src/collab/net.c", "UNVIEWED"},
    {15, "tests/test_collab.c", "DISMISSED"},
    {12, "src/collab/relay.c", "UNVIEWED"},
};
static long long g_next_comment = 601, g_next_review = 7001;
static const char *g_log_path;
static int g_port;

static const char k_log[] =
    "2026-12-10T10:15:02.1234567Z ##[group]Run make test\n"
    "2026-12-10T10:15:02.2000000Z make test\n"
    "2026-12-10T10:15:40.0000000Z [1/3] Building C object src/collab/session.c.o\n"
    "2026-12-10T10:15:41.0000000Z src/collab/session.c:88:14: warning: unused variable 'left' "
    "[-Wunused-variable]\n"
    "2026-12-10T10:16:10.0000000Z \x1b[31mFAILED\x1b[0m collab_session_reopens\n"
    "2026-12-10T10:16:10.0000000Z tests/test_collab.c:214: CHECK failed: session_state(s) == "
    "SESSION_OPEN\n"
    "2026-12-10T10:16:10.1000000Z tests/test_collab.c:230: CHECK_EQ failed: 3 != 4\n"
    "2026-12-10T10:16:11.0000000Z 412 passed, 2 failed (clang version 17.0.6, see "
    "https://example.com/acme/widgets/actions/runs/77)\n"
    "2026-12-10T10:16:11.5000000Z ##[error]Process completed with exit code 1.\n";

static void add_comment(long long id, long long reply_to, int pull, const char *path, int line,
                        int start_line, bool left, const char *author, const char *commit,
                        Str body) {
    if (g_comment_count == MAX_COMMENTS) return;
    Comment *c = &g_comments[g_comment_count++];
    *c = (Comment){
        .id = id, .reply_to = reply_to, .pull = pull, .line = line, .start_line = start_line};
    c->left = left;
    snprintf(c->path, sizeof c->path, "%s", path);
    snprintf(c->author, sizeof c->author, "%s", author);
    snprintf(c->commit, sizeof c->commit, "%s", commit);
    c->body = malloc(body.len + 1);
    memcpy(c->body, body.ptr, body.len);
    c->body[body.len] = 0;
}

static Note g_notes[MAX_NOTES];
static int g_note_count;
static long long g_next_note = 901;

static void add_note(long long id, int pull, const char *author, Str body) {
    if (g_note_count == MAX_NOTES) return;
    Note *n = &g_notes[g_note_count++];
    *n = (Note){.id = id, .pull = pull};
    snprintf(n->author, sizeof n->author, "%s", author);
    n->body = malloc(body.len + 1);
    memcpy(n->body, body.ptr, body.len);
    n->body[body.len] = 0;
}

static void add_thread(const char *node, long long first, int pull, bool resolved) {
    if (g_thread_count == MAX_THREADS) return;
    Thread *t = &g_threads[g_thread_count++];
    *t = (Thread){.first = first, .pull = pull, .resolved = resolved};
    snprintf(t->node, sizeof t->node, "%s", node);
}

static void seed(void) {
    add_comment(501, 0, 15, "src/collab/session.c", 88, 0, false, ME, SHA_15,
                S("`left` is never read."));
    add_comment(502, 501, 15, "src/collab/session.c", 88, 0, false, "grace", SHA_15, S("Removed."));
    add_comment(503, 0, 15, "src/collab/session.c", 124, 120, false, "linus", SHA_15,
                S("Should this loop give up after the timeout?\n\nIt spins while the relay is "
                  "away."));
    add_comment(504, 0, 15, "src/collab/net.c", 40, 0, true, ME, SHA_15,
                S("Why was this check dropped?"));
    add_comment(505, 503, 15, "src/collab/session.c", 124, 120, false, ME, SHA_15,
                S("I think so too."));
    add_note(801, 15, "linus", S("Can this wait for the release?"));
    add_thread("PRRT_resolved1", 501, 15, true);
    add_thread("PRRT_open1", 503, 15, false);
    add_thread("PRRT_open2", 504, 15, false);
}

// --- sending ------------------------------------------------------------------------

static bool send_all(int fd, const void *data, usize len) {
    const u8 *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= (usize)n;
    }
    return true;
}

static void reply(int fd, int status, const char *type, Str body, const char *extra) {
    char head[640];
    snprintf(head, sizeof head,
             "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%sConnection: close\r\n"
             "\r\n",
             status,
             status < 300   ? "OK"
             : status < 400 ? "Found"
                            : "Error",
             type, body.len, extra ? extra : "");
    send_all(fd, head, strlen(head));
    send_all(fd, body.ptr, body.len);
}

static void reply_json(int fd, int status, ByteBuf *b) {
    reply(fd, status, "application/json; charset=utf-8", (Str){(const char *)b->items, b->len},
          NULL);
}

static void reply_message(int fd, int status, const char *message) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    json_key(&w, "documentation_url");
    json_write_str(&w, S("https://example.com/rest"));
    json_end_object(&w);
    reply_json(fd, status, &b);
    array_free(&b);
}

static void key_str(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    if (value)
        json_write_str(w, str_from_cstr(value));
    else
        json_write_null(w);
}

static void key_int(JsonWriter *w, const char *key, long long value) {
    json_key(w, key);
    json_write_int(w, value);
}

static void key_login(JsonWriter *w, const char *key, const char *login) {
    json_key(w, key);
    json_begin_object(w);
    key_str(w, "login", login);
    json_end_object(w);
}

// --- what is served -------------------------------------------------------------------

static const Pull *find_pull(long long number) {
    for (usize i = 0; i < ARRAY_LEN(k_pulls); i++)
        if (k_pulls[i].number == number) return &k_pulls[i];
    return NULL;
}

static void write_pull(JsonWriter *w, const Pull *p, bool whole) {
    char url[128];
    snprintf(url, sizeof url, "https://example.com/acme/widgets/pull/%d", p->number);
    json_begin_object(w);
    key_int(w, "number", p->number);
    key_str(w, "node_id", p->node);
    key_str(w, "state", "open");
    key_str(w, "title", p->title);
    key_str(w, "html_url", url);
    key_login(w, "user", p->author);
    json_key(w, "draft");
    json_write_bool(w, p->draft);
    key_str(w, "updated_at", p->updated);
    key_str(w, "body", whole ? p->body : NULL);
    json_key(w, "head");
    json_begin_object(w);
    key_str(w, "ref", p->head);
    key_str(w, "sha", p->sha);
    json_end_object(w);
    json_key(w, "base");
    json_begin_object(w);
    key_str(w, "ref", "main");
    json_end_object(w);
    json_key(w, "requested_reviewers");
    json_begin_array(w);
    json_begin_object(w);
    key_str(w, "login", p->reviewer);
    json_end_object(w);
    json_end_array(w);
    json_end_object(w);
}

static void write_comment(JsonWriter *w, const Comment *c) {
    char url[160];
    snprintf(url, sizeof url, "https://example.com/acme/widgets/pull/%d#discussion_r%lld", c->pull,
             c->id);
    json_begin_object(w);
    key_int(w, "id", c->id);
    key_str(w, "path", c->path);
    key_int(w, "line", c->line);
    json_key(w, "start_line");
    if (c->start_line)
        json_write_int(w, c->start_line);
    else
        json_write_null(w);
    key_str(w, "side", c->left ? "LEFT" : "RIGHT");
    key_str(w, "body", c->body);
    key_login(w, "user", c->author);
    key_str(w, "created_at", "2026-12-10T12:00:00Z");
    key_str(w, "commit_id", c->commit);
    key_str(w, "html_url", url);
    if (c->reply_to) key_int(w, "in_reply_to_id", c->reply_to);
    json_end_object(w);
}

// The value of a parameter of the query, or the fallback.
static long long query_int(Str path, const char *name, long long fallback) {
    usize q = str_find_char(path, '?');
    if (q == STR_NPOS) return fallback;
    char pattern[32];
    snprintf(pattern, sizeof pattern, "%s=", name);
    Str rest = str_sub(path, q, path.len);
    for (usize at = 1; at < rest.len;) {
        Str part = str_sub(rest, at, rest.len);
        usize amp = str_find_char(part, '&');
        if (amp != STR_NPOS) part = str_sub(part, 0, amp);
        if (str_starts_with(part, str_from_cstr(pattern))) {
            long long n = 0;
            for (usize i = strlen(pattern);
                 i < part.len && part.ptr[i] >= '0' && part.ptr[i] <= '9'; i++)
                n = n * 10 + (part.ptr[i] - '0');
            return n;
        }
        at += part.len + 1;
    }
    return fallback;
}

// The items [first, last) of the page the query asks for, out of `total`.
static void page_of(Str path, int total, int *first, int *last) {
    long long per = query_int(path, "per_page", 30), page = query_int(path, "page", 1);
    if (per < 1) per = 30;
    if (page < 1) page = 1;
    long long from = (page - 1) * per;
    *first = (int)MIN(from, (long long)total);
    *last = (int)MIN(from + per, (long long)total);
}

// The number at the start of s, and what follows it; -1 when there is none.
static long long leading_number(Str s, Str *rest) {
    long long n = 0;
    usize i = 0;
    while (i < s.len && i < 15 && s.ptr[i] >= '0' && s.ptr[i] <= '9')
        n = n * 10 + (s.ptr[i++] - '0');
    *rest = str_sub(s, i, s.len);
    return i ? n : -1;
}

static void serve_pulls(int fd, Str path) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    int first, last;
    page_of(path, (int)ARRAY_LEN(k_pulls), &first, &last);
    json_begin_array(&w);
    for (int i = first; i < last; i++) write_pull(&w, &k_pulls[i], false);
    json_end_array(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static void serve_checks(int fd, Str sha, Str path) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    int total = 0, first, last, seen = 0;
    for (usize i = 0; i < ARRAY_LEN(g_checks); i++)
        total += str_eq(sha, str_from_cstr(g_checks[i].sha));
    page_of(path, total, &first, &last);
    json_begin_object(&w);
    key_int(&w, "total_count", total);
    json_key(&w, "check_runs");
    json_begin_array(&w);
    for (usize i = 0; i < ARRAY_LEN(g_checks); i++) {
        const Check *k = &g_checks[i];
        if (!str_eq(sha, str_from_cstr(k->sha))) continue;
        int at = seen++;
        if (at < first || at >= last) continue;
        char url[128];
        snprintf(url, sizeof url, "https://example.com/acme/widgets/actions/runs/77/job/%lld",
                 k->id);
        json_begin_object(&w);
        key_int(&w, "id", k->id);
        key_str(&w, "name", k->name);
        key_str(&w, "status", k->status);
        key_str(&w, "conclusion", k->conclusion);
        key_str(&w, "started_at", strcmp(k->status, "queued") ? "2026-12-10T10:15:00Z" : NULL);
        key_str(&w, "completed_at", k->conclusion ? "2026-12-10T10:16:12Z" : NULL);
        key_str(&w, "html_url", url);
        json_key(&w, "app");
        json_begin_object(&w);
        key_str(&w, "slug", "github-actions");
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static Check *find_check(long long id) {
    for (usize i = 0; i < ARRAY_LEN(g_checks); i++)
        if (g_checks[i].id == id) return &g_checks[i];
    return NULL;
}

static void serve_blob(int fd, long long job) {
    if (job == BIG_JOB) {
        // Five megabytes of numbered lines, the last of which says so.
        ByteBuf b = {0};
        char line[96];
        for (int i = 0; b.len < MB(5); i++) {
            int n = snprintf(line, sizeof line,
                             "2026-12-10T10:00:00.0000000Z line %07d of a long log\n", i);
            array_append(&b, (const u8 *)line, (usize)n);
        }
        const char *end = "the last line\n";
        array_append(&b, (const u8 *)end, strlen(end));
        reply(fd, 200, "text/plain", (Str){(const char *)b.items, b.len}, NULL);
        array_free(&b);
    } else if (job == 9106) {
        reply(fd, 200, "text/plain", S(k_log), NULL);
    } else if (find_check(job)) {
        reply(fd, 200, "text/plain", S("2026-12-10T10:15:02.0000000Z ok\n"), NULL);
    } else {
        reply_message(fd, 404, "Not Found");
    }
}

static void serve_comments(int fd, long long pull, Str path) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    int total = 0, first, last, seen = 0;
    for (int i = 0; i < g_comment_count; i++) total += g_comments[i].pull == pull;
    page_of(path, total, &first, &last);
    json_begin_array(&w);
    for (int i = 0; i < g_comment_count; i++) {
        if (g_comments[i].pull != pull) continue;
        int at = seen++;
        if (at >= first && at < last) write_comment(&w, &g_comments[i]);
    }
    json_end_array(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static void write_note(JsonWriter *w, const Note *n) {
    char url[160];
    snprintf(url, sizeof url, "https://example.com/acme/widgets/pull/%d#issuecomment-%lld", n->pull,
             n->id);
    json_begin_object(w);
    key_int(w, "id", n->id);
    key_str(w, "body", n->body);
    key_login(w, "user", n->author);
    key_str(w, "created_at", "2026-12-10T13:00:00Z");
    key_str(w, "html_url", url);
    json_end_object(w);
}

static void serve_notes(int fd, long long pull, Str path) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    int total = 0, first, last, seen = 0;
    for (int i = 0; i < g_note_count; i++) total += g_notes[i].pull == pull;
    page_of(path, total, &first, &last);
    json_begin_array(&w);
    for (int i = 0; i < g_note_count; i++) {
        if (g_notes[i].pull != pull) continue;
        int at = seen++;
        if (at >= first && at < last) write_note(&w, &g_notes[i]);
    }
    json_end_array(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static void serve_note(int fd, long long pull, const JsonValue *req) {
    Str body = json_str(json_get(req, "body"), S(""));
    if (!body.len || g_note_count == MAX_NOTES) {
        reply_message(fd, 422, "Validation Failed");
        return;
    }
    add_note(g_next_note++, (int)pull, ME, body);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    write_note(&w, &g_notes[g_note_count - 1]);
    reply_json(fd, 201, &b);
    array_free(&b);
}

static void serve_reply(int fd, long long pull, long long to, const JsonValue *req) {
    Str body = json_str(json_get(req, "body"), S(""));
    const Comment *root = NULL;
    for (int i = 0; i < g_comment_count; i++)
        if (g_comments[i].id == to && g_comments[i].pull == pull) root = &g_comments[i];
    if (!root) {
        reply_message(fd, 404, "Not Found");
        return;
    }
    if (!body.len || g_comment_count == MAX_COMMENTS) {
        reply_message(fd, 422, "Validation Failed");
        return;
    }
    long long top = root->reply_to ? root->reply_to : root->id;
    add_comment(g_next_comment++, top, (int)pull, root->path, root->line, root->start_line,
                root->left, ME, root->commit, body);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    write_comment(&w, &g_comments[g_comment_count - 1]);
    reply_json(fd, 201, &b);
    array_free(&b);
}

static void serve_review(int fd, const Pull *pull, const JsonValue *req) {
    Str event = json_str(json_get(req, "event"), S(""));
    Str commit = json_str(json_get(req, "commit_id"), S(""));
    const JsonValue *comments = json_get(req, "comments");
    const char *state = str_eq(event, S("APPROVE"))           ? "APPROVED"
                        : str_eq(event, S("REQUEST_CHANGES")) ? "CHANGES_REQUESTED"
                        : str_eq(event, S("COMMENT"))         ? "COMMENTED"
                                                              : NULL;
    if (!state || !str_eq(commit, str_from_cstr(pull->sha))) {
        reply_message(fd, 422, "Validation Failed");
        return;
    }
    if (!strcmp(pull->author, ME) && strcmp(state, "COMMENTED")) {
        reply_message(fd, 422, "Can not approve your own pull request");
        return;
    }
    u32 n = comments && comments->type == JSON_ARRAY ? comments->item_count : 0;
    for (u32 i = 0; i < n; i++) {
        const JsonValue *c = comments->items[i];
        Str path = json_str(json_get(c, "path"), S("")),
            body = json_str(json_get(c, "body"), S(""));
        long long line = json_int(json_get(c, "line"), 0);
        if (!path.len || path.len > 100 || !body.len || line < 1) {
            reply_message(fd, 422, "Validation Failed");
            return;
        }
    }
    for (u32 i = 0; i < n; i++) {
        const JsonValue *c = comments->items[i];
        char path[128], node[40];
        snprintf(path, sizeof path, "%.*s", STR_ARG(json_str(json_get(c, "path"), S(""))));
        long long id = g_next_comment++;
        snprintf(node, sizeof node, "PRRT_new%lld", id);
        add_comment(id, 0, pull->number, path, (int)json_int(json_get(c, "line"), 0),
                    (int)json_int(json_get(c, "start_line"), 0),
                    str_eq(json_str(json_get(c, "side"), S("")), S("LEFT")), ME, pull->sha,
                    json_str(json_get(c, "body"), S("")));
        add_thread(node, id, pull->number, false);
    }
    char url[128];
    long long id = g_next_review++;
    snprintf(url, sizeof url, "https://example.com/acme/widgets/pull/%d#pullrequestreview-%lld",
             pull->number, id);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    key_int(&w, "id", id);
    key_str(&w, "state", state);
    key_str(&w, "html_url", url);
    key_login(&w, "user", ME);
    json_end_object(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

// --- GraphQL ------------------------------------------------------------------------------

static void graphql_error(int fd, const char *message) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "data");
    json_write_null(&w);
    json_key(&w, "errors");
    json_begin_array(&w);
    json_begin_object(&w);
    key_str(&w, "type", "NOT_FOUND");
    key_str(&w, "message", message);
    json_end_object(&w);
    json_end_array(&w);
    json_end_object(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

// A cursor is "c" and the index of the item the next page starts with.
static int cursor_index(Str cursor) {
    Str rest;
    long long n = cursor.len > 1 && cursor.ptr[0] == 'c'
                      ? leading_number(str_sub(cursor, 1, cursor.len), &rest)
                      : 0;
    return n < 0 ? 0 : (int)n;
}

static void write_page_info(JsonWriter *w, int end, int total) {
    char cursor[24];
    snprintf(cursor, sizeof cursor, "c%d", end);
    json_key(w, "pageInfo");
    json_begin_object(w);
    json_key(w, "hasNextPage");
    json_write_bool(w, end < total);
    key_str(w, "endCursor", end < total ? cursor : NULL);
    json_end_object(w);
}

// Opens {"data":{"repository":{"pullRequest":{ and leaves the writer inside it.
static void begin_pull(JsonWriter *w) {
    json_begin_object(w);
    json_key(w, "data");
    json_begin_object(w);
    json_key(w, "repository");
    json_begin_object(w);
    json_key(w, "pullRequest");
    json_begin_object(w);
}

static void end_pull(JsonWriter *w) {
    for (int i = 0; i < 4; i++) json_end_object(w);
}

static void graphql_list(int fd, const JsonValue *vars, bool files) {
    const Pull *pull = find_pull(json_int(json_get(vars, "number"), 0));
    if (!pull || !str_eq(json_str(json_get(vars, "owner"), S("")), S("acme")) ||
        !str_eq(json_str(json_get(vars, "repo"), S("")), S("widgets"))) {
        graphql_error(fd, "Could not resolve to a PullRequest with the number given.");
        return;
    }
    long long per = json_int(json_get(vars, "first"), 0);
    if (per < 1 || per > 100) {
        graphql_error(fd, "Requesting 0 or more than 100 records is not allowed.");
        return;
    }
    int from = cursor_index(json_str(json_get(vars, "after"), S("")));
    int total = 0, seen = 0;
    if (files) {
        for (usize i = 0; i < ARRAY_LEN(g_files); i++) total += g_files[i].pull == pull->number;
    } else {
        for (int i = 0; i < g_thread_count; i++) total += g_threads[i].pull == pull->number;
    }
    int end = (int)MIN((long long)from + per, (long long)total);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    begin_pull(&w);
    key_str(&w, "id", pull->node);
    json_key(&w, files ? "files" : "reviewThreads");
    json_begin_object(&w);
    write_page_info(&w, end, total);
    json_key(&w, "nodes");
    json_begin_array(&w);
    for (usize i = 0; files && i < ARRAY_LEN(g_files); i++) {
        if (g_files[i].pull != pull->number) continue;
        int at = seen++;
        if (at < from || at >= end) continue;
        json_begin_object(&w);
        key_str(&w, "path", g_files[i].path);
        key_str(&w, "viewerViewedState", g_files[i].state);
        json_end_object(&w);
    }
    for (int i = 0; !files && i < g_thread_count; i++) {
        if (g_threads[i].pull != pull->number) continue;
        int at = seen++;
        if (at < from || at >= end) continue;
        json_begin_object(&w);
        key_str(&w, "id", g_threads[i].node);
        json_key(&w, "isResolved");
        json_write_bool(&w, g_threads[i].resolved);
        json_key(&w, "comments");
        json_begin_object(&w);
        json_key(&w, "nodes");
        json_begin_array(&w);
        json_begin_object(&w);
        key_int(&w, "databaseId", g_threads[i].first);
        json_end_object(&w);
        json_end_array(&w);
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    end_pull(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static void graphql_done(int fd, const char *field) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "data");
    json_begin_object(&w);
    json_key(&w, field);
    json_begin_object(&w);
    json_key(&w, "clientMutationId");
    json_write_null(&w);
    json_end_object(&w);
    json_end_object(&w);
    json_end_object(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static bool has(Str s, const char *word) {
    return str_find(s, str_from_cstr(word)) != STR_NPOS;
}

static void graphql(int fd, const JsonValue *req) {
    Str query = json_str(json_get(req, "query"), S(""));
    const JsonValue *vars = json_get(req, "variables");
    Str id = json_str(json_get(vars, "id"), S(""));
    if (has(query, "reviewThreads(") || has(query, "viewerViewedState")) {
        graphql_list(fd, vars, has(query, "viewerViewedState"));
    } else if (has(query, "esolveReviewThread(")) {
        bool resolve = !has(query, "unresolveReviewThread(");
        for (int i = 0; i < g_thread_count; i++) {
            if (!str_eq(id, str_from_cstr(g_threads[i].node))) continue;
            g_threads[i].resolved = resolve;
            graphql_done(fd, resolve ? "resolveReviewThread" : "unresolveReviewThread");
            return;
        }
        graphql_error(fd, "Could not resolve to a node with the global id given.");
    } else if (has(query, "arkFileAsViewed(")) {
        bool mark = !has(query, "unmarkFileAsViewed(");
        Str path = json_str(json_get(vars, "path"), S(""));
        for (usize i = 0; i < ARRAY_LEN(g_files); i++) {
            const Pull *pull = find_pull(g_files[i].pull);
            if (!str_eq(id, str_from_cstr(pull->node))) continue;
            if (!str_eq(path, str_from_cstr(g_files[i].path))) continue;
            g_files[i].state = mark ? "VIEWED" : "UNVIEWED";
            graphql_done(fd, mark ? "markFileAsViewed" : "unmarkFileAsViewed");
            return;
        }
        graphql_error(fd, "Could not resolve file for path.");
    } else {
        graphql_error(fd, "Field is not defined.");
    }
}

// --- one request ----------------------------------------------------------------------------

static Str header(Str head, const char *name) {
    usize n = strlen(name);
    for (usize pos = 0; pos < head.len;) {
        usize nl = str_find_char(str_sub(head, pos, head.len), '\n');
        usize end = nl == STR_NPOS ? head.len : pos + nl;
        Str line = str_sub(head, pos, end);
        pos = end + 1;
        if (line.len <= n || line.ptr[n] != ':') continue;
        bool same = true;
        for (usize i = 0; i < n && same; i++) {
            char c = line.ptr[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            same = c == name[i];
        }
        if (same) return str_trim(str_sub(line, n + 1, line.len));
    }
    return S("");
}

static void record(Str method, Str path, bool auth, Str body) {
    if (!g_log_path) return;
    FILE *f = fopen(g_log_path, "a");
    if (!f) return;
    fprintf(f, "%.*s %.*s auth=%s ", STR_ARG(method), STR_ARG(path), auth ? "yes" : "no");
    for (usize i = 0; i < body.len; i++) fputc((u8)body.ptr[i] < ' ' ? ' ' : body.ptr[i], f);
    fputc('\n', f);
    fclose(f);
}

static void repo_request(int fd, Str method, Str rest, const JsonValue *req) {
    bool get = str_eq(method, S("GET")), post = str_eq(method, S("POST"));
    Str after;
    if (str_starts_with(rest, S("pulls?")) || str_eq(rest, S("pulls"))) {
        if (get) serve_pulls(fd, rest);
    } else if (str_starts_with(rest, S("pulls/"))) {
        long long number = leading_number(str_sub(rest, 6, rest.len), &after);
        const Pull *pull = find_pull(number);
        if (!pull) {
            reply_message(fd, 404, "Not Found");
        } else if (get && !after.len) {
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            write_pull(&w, pull, true);
            reply_json(fd, 200, &b);
            array_free(&b);
        } else if (get &&
                   (str_eq(after, S("/comments")) || str_starts_with(after, S("/comments?")))) {
            serve_comments(fd, number, after);
        } else if (post && str_eq(after, S("/reviews")) && req) {
            serve_review(fd, pull, req);
        } else if (post && str_starts_with(after, S("/comments/")) && req) {
            Str tail;
            long long to = leading_number(str_sub(after, 10, after.len), &tail);
            if (str_eq(tail, S("/replies")))
                serve_reply(fd, number, to, req);
            else
                reply_message(fd, 404, "Not Found");
        } else {
            reply_message(fd, 404, "Not Found");
        }
    } else if (str_starts_with(rest, S("issues/"))) {
        long long number = leading_number(str_sub(rest, 7, rest.len), &after);
        bool comments = str_eq(after, S("/comments")) || str_starts_with(after, S("/comments?"));
        if (!find_pull(number) || !comments)
            reply_message(fd, 404, "Not Found");
        else if (get)
            serve_notes(fd, number, after);
        else if (post && req)
            serve_note(fd, number, req);
        else
            reply_message(fd, 404, "Not Found");
    } else if (get && str_starts_with(rest, S("commits/"))) {
        Str tail = str_sub(rest, 8, rest.len);
        usize slash = str_find_char(tail, '/');
        Str sha = str_sub(tail, 0, MIN(slash, tail.len));
        Str what = str_sub(tail, sha.len, tail.len);
        if (str_starts_with(what, S("/check-runs")))
            serve_checks(fd, sha, what);
        else
            reply_message(fd, 404, "Not Found");
    } else if (str_starts_with(rest, S("actions/jobs/"))) {
        long long job = leading_number(str_sub(rest, 13, rest.len), &after);
        Check *check = find_check(job);
        if (get && str_eq(after, S("/logs")) && (check || job == BIG_JOB)) {
            char extra[128];
            snprintf(extra, sizeof extra, "Location: http://127.0.0.1:%d/blob/%lld\r\n", g_port,
                     job);
            reply(fd, 302, "text/plain", S(""), extra);
        } else if (post && str_eq(after, S("/rerun")) && check) {
            check->status = "queued";
            check->conclusion = NULL;
            reply(fd, 201, "application/json", S("{}"), NULL);
        } else {
            reply_message(fd, 404, "Not Found");
        }
    } else {
        reply_message(fd, 404, "Not Found");
    }
}

// What the update check asks: the latest release, and the commits of main past one.
static void serve_updates(int fd, Str rest) {
    static const char *const subjects[] = {
        "Check for updates from releases or commits", "Keep notebook outputs across a restart",
        "Search large projects without rescanning",   "Draw the minimap on the thread pool",
        "Fix a leak in the terminal's scrollback",    "Bump the version to 99.1.0"};
    bool newer = str_starts_with(rest, S("newer/")), current = str_starts_with(rest, S("current/"));
    Str what = str_sub(rest, MIN(str_find_char(rest, '/'), rest.len), rest.len);
    bool release = str_eq(what, S("/releases/latest"));
    bool compare = str_starts_with(what, S("/compare/")) && str_ends_with(what, S("...main"));
    if (str_starts_with(rest, S("broken/"))) {
        reply(fd, 200, "application/json", S("{\"tag_name\":\"v99.1.0\",\"commits\":["), NULL);
        return;
    }
    if (!(newer || current) || !(release || compare)) {
        reply_message(fd, 404, "Not Found");
        return;
    }
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    if (release) {
        key_str(&w, "tag_name", newer ? "v99.1.0" : "v0.0.1");
        json_key(&w, "draft");
        json_write_bool(&w, false);
        json_key(&w, "prerelease");
        json_write_bool(&w, false);
        key_str(&w, "html_url",
                newer ? "https://example.com/wye/newer/releases/tag/v99.1.0"
                      : "https://example.com/wye/current/releases/tag/v0.0.1");
        key_str(&w, "body",
                "Wye is a code editor.\r\n\r\nSince 99.0.0:\r\n\r\n"
                "- Updates are looked for, as releases or as commits.\r\n"
                "- Notebook outputs are kept when a kernel restarts.\r\n"
                "- Project search is faster on large folders.\r\n"
                "- The minimap is drawn on the thread pool.\r\n"
                "- A leak in the terminal's scrollback is fixed.\r\n"
                "- Thirty more languages.\r\n\r\nBuild from source with `make release`.");
    } else {
        u32 ahead = newer ? ARRAY_LEN(subjects) : 0;
        key_str(&w, "status", newer ? "ahead" : "identical");
        json_key(&w, "ahead_by");
        json_write_int(&w, ahead);
        key_str(&w, "html_url", "https://example.com/wye/newer/compare/build...main");
        json_key(&w, "commits");
        json_begin_array(&w);
        // Oldest first, as the service lists them.
        for (u32 i = ahead; i-- > 0;) {
            char sha[41];
            memset(sha, (char)('a' + i), 40);
            sha[40] = 0;
            json_begin_object(&w);
            key_str(&w, "sha", sha);
            json_key(&w, "commit");
            json_begin_object(&w);
            char message[160];
            snprintf(message, sizeof message, "%s\n\nIts body.", subjects[i]);
            key_str(&w, "message", message);
            json_end_object(&w);
            json_end_object(&w);
        }
        json_end_array(&w);
    }
    json_end_object(&w);
    reply_json(fd, 200, &b);
    array_free(&b);
}

static void *serve(void *arg) {
    int fd = (int)(intptr_t)arg;
    ByteBuf in = {0};
    usize head_end = 0, length = 0;
    char buf[65536];
    for (;;) {
        if (!head_end) {
            for (usize i = 3; i < in.len && !head_end; i++)
                if (!memcmp(in.items + i - 3, "\r\n\r\n", 4)) head_end = i + 1;
            if (head_end) {
                Str cl = header((Str){(const char *)in.items, head_end}, "content-length");
                for (usize k = 0; k < cl.len && cl.ptr[k] >= '0' && cl.ptr[k] <= '9'; k++)
                    length = length * 10 + (usize)(cl.ptr[k] - '0');
            }
        }
        if (head_end && in.len >= head_end + length) break;
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n <= 0 || in.len > MB(16)) goto out;
        array_append(&in, (const u8 *)buf, (usize)n);
    }
    {
        Str head = {(const char *)in.items, head_end};
        Str body = {(const char *)in.items + head_end, length};
        usize sp = str_find_char(head, ' ');
        Str method = str_sub(head, 0, sp), rest = str_sub(head, sp + 1, head.len);
        Str path = str_sub(rest, 0, MIN(str_find_char(rest, ' '), rest.len));
        Str auth = header(head, "authorization");
        Str token = str_starts_with(auth, S("Bearer ")) ? str_sub(auth, 7, auth.len) : S("");
        Arena *arena = arena_new(0);
        const JsonValue *req = body.len ? json_parse(arena, body, NULL) : NULL;
        pthread_mutex_lock(&g_mutex);
        record(method, path, auth.len != 0, body);
        if (str_starts_with(path, S("/blob/"))) {
            Str after;
            serve_blob(fd, leading_number(str_sub(path, 6, path.len), &after));
        } else if (str_starts_with(path, S("/repos/wye/"))) {
            serve_updates(fd, str_sub(path, 11, path.len));
        } else if (!token.len) {
            reply_message(fd, 401, "Requires authentication");
        } else if (str_eq(token, S("expired"))) {
            reply_message(fd, 401, "Bad credentials");
        } else if (str_eq(path, S("/user"))) {
            reply(fd, 200, "application/json", S("{\"login\":\"" ME "\",\"id\":1}"), NULL);
        } else if (str_eq(path, S("/graphql")) && str_eq(method, S("POST")) && req) {
            graphql(fd, req);
        } else if (str_starts_with(path, S("/repos/acme/widgets/"))) {
            repo_request(fd, method, str_sub(path, 20, path.len), req);
        } else if (str_starts_with(path, S("/repos/acme/broken/"))) {
            reply(fd, 200, "application/json", S("[{\"number\":1,\"head\":{\"ref\":"), NULL);
        } else if (str_starts_with(path, S("/repos/acme/scalar/"))) {
            reply(fd, 200, "application/json", S("42"), NULL);
        } else if (str_starts_with(path, S("/repos/acme/slow/"))) {
            pthread_mutex_unlock(&g_mutex);
            sleep(3);
            pthread_mutex_lock(&g_mutex);
            reply(fd, 200, "application/json", S("[]"), NULL);
        } else if (str_starts_with(path, S("/repos/acme/echo/"))) {
            char message[700];
            snprintf(message, sizeof message, "The token %.*s may not read this repository",
                     (int)MIN(token.len, (usize)520), token.ptr);
            reply_message(fd, 403, message);
        } else {
            reply_message(fd, 404, "Not Found");
        }
        pthread_mutex_unlock(&g_mutex);
        arena_free(arena);
    }
out:
    array_free(&in);
    shutdown(fd, SHUT_WR);
    close(fd);
    scratch_release();
    return NULL;
}

static void *watch_stdin(void *arg) {
    UNUSED(arg);
    char c;
    while (read(0, &c, 1) > 0) {
    }
    _exit(0);
}

int main(int argc, char **argv) {
    const char *port_file = NULL;
    bool stay = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port-file") && i + 1 < argc)
            port_file = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc)
            g_log_path = argv[++i];
        else if (!strcmp(argv[i], "--stay"))
            stay = true;
    }
    signal(SIGPIPE, SIG_IGN);
    seed();
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(s, 64) != 0 ||
        getsockname(s, (struct sockaddr *)&addr, &len) != 0) {
        perror("fake_github");
        return 1;
    }
    g_port = ntohs(addr.sin_port);
    printf("PORT %d\n", g_port);
    fflush(stdout);
    if (port_file) {
        FILE *f = fopen(port_file, "w");
        if (f) {
            fprintf(f, "%d\n", g_port);
            fclose(f);
        }
    }
    pthread_t t;
    if (!stay) pthread_create(&t, NULL, watch_stdin, NULL);
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd < 0) continue;
        pthread_t worker;
        if (pthread_create(&worker, NULL, serve, (void *)(intptr_t)fd) == 0)
            pthread_detach(worker);
        else
            close(fd);
    }
}
