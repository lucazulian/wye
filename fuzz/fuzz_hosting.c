// What a hosting service answers (GitHub, GitLab or Bitbucket), a job's log and a remote's URL
// come from other people:
//  - any bytes, JSON assembled from the keys and values the service uses, the same damaged,
//    and text made of pieces of paths, times and URLs are read or refused by every parser, with
//    counts inside their bounds, one-line names and nothing left behind by a failure;
//  - comments are grouped into threads that hold each of them once;
//  - references found in any text are inside it, in order, apart, and name a line;
//  - a remote that parses is written and parsed back the same;
//  - an error message is one bounded line that never holds the token.
#include "base/arena.h"
#include "base/array.h"
#include "net/hosting.h"
#include "net/hosting_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void one_line(Str s) {
    if (s.len > HOST_MAX_NAME) abort();
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < ' ' || s.ptr[i] == 0x7f) abort();
}

static void web(Str s) {
    one_line(s);
    if (s.len && !str_starts_with(s, S("http://")) && !str_starts_with(s, S("https://"))) abort();
}

static void check_pull(const HostPull *p) {
    if (!p->number || !p->head_ref.len || !p->head_sha.len) abort();
    one_line(p->title), one_line(p->author), one_line(p->head_ref), one_line(p->base_ref);
    one_line(p->node_id);
    web(p->url);
    if (p->body.len > HOST_MAX_TEXT || p->reviewer_count > HOST_MAX_REVIEWERS || p->updated < 0)
        abort();
    for (u32 i = 0; i < p->reviewer_count; i++) {
        one_line(p->reviewers[i]);
        if (!p->reviewers[i].len) abort();
    }
    hosting_pull_kind(p, p->author);
}

static void check_comment(const HostComment *c) {
    if (!c->id || !c->path.len || c->body.len > HOST_MAX_TEXT || c->created < 0) abort();
    one_line(c->path), one_line(c->author), one_line(c->commit_id);
    web(c->url);
}

// A comment of a service that may leave its path empty (one on no line).
static void check_comment_lines(const HostComment *c) {
    if (!c->id || c->body.len > HOST_MAX_TEXT || c->created < 0) abort();
    if (c->start_line && c->start_line >= c->line) abort();
    one_line(c->path), one_line(c->author), one_line(c->commit_id);
    web(c->url);
}

static void check_note(const HostNote *n) {
    if (!n->id || n->body.len > HOST_MAX_TEXT || n->created < 0) abort();
    one_line(n->author);
    web(n->url);
}

static void check_checks(Arena *arena, const HostCheck *checks, u32 count) {
    if (count > HOST_MAX_CHECKS) abort();
    for (u32 i = 0; i < count; i++) {
        if (!checks[i].name.len) abort();
        one_line(checks[i].name), one_line(checks[i].status), one_line(checks[i].conclusion);
        one_line(checks[i].job);
        web(checks[i].url);
    }
    HostCheckSummary s = hosting_check_summary(checks, count);
    if (s.passed + s.failed + s.pending + s.skipped != count) abort();
    if (!hosting_check_summary_text(arena, s).len) abort();
}

// GitLab's answers, and lines found in any text taken as a diff.
static void check_gitlab(Arena *arena, Str text) {
    Str error = S(""), login;
    u32 count;
    if (gitlab_parse_user(arena, text, &login, &error))
        one_line(login);
    else if (login.len)
        abort();
    HostPull *pulls, pull;
    if (gitlab_parse_pulls(arena, text, &pulls, &count, &error)) {
        if (count > HOST_MAX_PULLS) abort();
        for (u32 i = 0; i < count; i++) check_pull(&pulls[i]);
    } else if (count || pulls) {
        abort();
    }
    GitlabRefs refs;
    if (gitlab_parse_pull(arena, text, &pull, &refs, &error)) {
        check_pull(&pull);
        one_line(refs.base_sha), one_line(refs.start_sha), one_line(refs.head_sha);
    } else if (pull.number) {
        abort();
    }
    u64 id;
    gitlab_parse_pipelines(arena, text, &id, &error);
    HostCheck *checks;
    if (gitlab_parse_jobs(arena, text, &checks, &count, &error)) {
        check_checks(arena, checks, count);
        for (u32 i = 0; i < count; i++) {
            if (!checks[i].id || !checks[i].job.len) abort();
            if (checks[i].completed < 0 || checks[i].started < 0) abort();
        }
    } else if (count || checks) {
        abort();
    }
    GitlabDiscussion *ds;
    if (gitlab_parse_discussions(arena, text, S("b2b2b2b2"), &ds, &count, &error)) {
        u32 notes = 0;
        for (u32 i = 0; i < count; i++) {
            one_line(ds[i].id);
            for (u32 k = 0; k < ds[i].count; k++) {
                check_comment_lines(&ds[i].notes[k]);
                if (k && ds[i].notes[k].in_reply_to != ds[i].notes[0].id) abort();
            }
            notes += ds[i].count;
        }
        if (notes > HOST_MAX_COMMENTS) abort();
    } else if (count || ds) {
        abort();
    }
    HostComment note;
    if (gitlab_parse_note(arena, text, &note, &error))
        check_comment_lines(&note);
    else if (note.id)
        abort();
    GitlabFileDiff *files;
    if (gitlab_parse_diffs(arena, text, &files, &count, &error)) {
        if (count > HOST_MAX_FILES) abort();
        for (u32 i = 0; i < count; i++) one_line(files[i].new_path), one_line(files[i].old_path);
    } else if (count || files) {
        abort();
    }
    gitlab_parse_draft(arena, text, &id, &error);
    // Any text as a diff: a line found is on its side, and a number of the other is never 0
    // unless the line is added or removed.
    for (u32 line = 1; line <= 6; line++) {
        for (u32 side = 0; side < 2; side++) {
            GitlabLine l;
            if (!gitlab_diff_line(text, (HostSide)side, line, &l)) continue;
            if ((side == HOST_SIDE_RIGHT ? l.new_line : l.old_line) != line) abort();
            if (l.added && l.removed) abort();
            if (!l.added && !l.removed && (!l.old_line || !l.new_line)) abort();
            Str code = gitlab_line_code(arena, S("a.c"), &l);
            if (code.len < 44) abort();
        }
    }
}

static void check_bitbucket(Arena *arena, Str text) {
    Str error = S(""), login, uuid, hash;
    u32 count;
    bool more;
    if (bitbucket_parse_user(arena, text, &login, &error))
        one_line(login);
    else if (login.len)
        abort();
    HostPull *pulls, pull;
    if (bitbucket_parse_pulls(arena, text, &pulls, &count, &more, &error)) {
        if (count > HOST_MAX_PULLS) abort();
        for (u32 i = 0; i < count; i++) check_pull(&pulls[i]);
    } else if (count || pulls) {
        abort();
    }
    if (bitbucket_parse_pull(arena, text, &pull, &error))
        check_pull(&pull);
    else if (pull.number)
        abort();
    HostCheck *checks;
    if (bitbucket_parse_statuses(arena, text, &checks, &count, &more, &error)) {
        check_checks(arena, checks, count);
        for (u32 i = 0; i < count; i++)
            if (checks[i].job.len) abort();
    } else if (count || checks) {
        abort();
    }
    if (bitbucket_parse_pipelines(arena, text, &uuid, &error)) one_line(uuid);
    if (bitbucket_parse_steps(arena, text, S("{1-2}"), &checks, &count, &more, &error)) {
        check_checks(arena, checks, count);
        for (u32 i = 0; i < count; i++) {
            HostRequest req;
            HostClient c = {.provider = HOST_BITBUCKET,
                            .api_base = S("https://api.bitbucket.org/2.0"),
                            .owner = S("acme"),
                            .repo = S("widgets")};
            // Every step's job asks for its log, at an address of the API.
            if (!bitbucket_req_step_log(arena, &c, checks[i].job, &req) ||
                !hosting_token_allowed(req.url, c.api_base))
                abort();
        }
    } else if (count || checks) {
        abort();
    }
    if (bitbucket_parse_commit(arena, text, &hash, &error) != (hash.len != 0)) abort();
    BitbucketComment *comments, comment;
    if (bitbucket_parse_comments(arena, text, &comments, &count, &more, &error)) {
        if (count > HOST_MAX_COMMENTS) abort();
        for (u32 i = 0; i < count; i++) check_comment_lines(&comments[i].c);
    } else if (count || comments) {
        abort();
    }
    if (bitbucket_parse_comment(arena, text, &comment, &error))
        check_comment_lines(&comment.c);
    else if (comment.c.id)
        abort();
}

static void check(Arena *arena, Str text) {
    usize size = text.len;
    Str error = S("");

    Str login;
    if (github_parse_user(arena, text, &login, &error)) {
        if (!login.len) abort();
        one_line(login);
    } else if (login.len || !error.len) {
        abort();
    }

    HostPull *pulls, pull;
    u32 count;
    if (github_parse_pulls(arena, text, &pulls, &count, &error)) {
        if (count > HOST_MAX_PULLS) abort();
        for (u32 i = 0; i < count; i++) check_pull(&pulls[i]);
    } else if (count || pulls) {
        abort();
    }
    if (github_parse_pull(arena, text, &pull, &error))
        check_pull(&pull);
    else if (pull.number)
        abort();

    HostCheck *checks;
    u32 total;
    if (github_parse_checks(arena, text, &checks, &count, &total, &error)) {
        if (count > HOST_MAX_CHECKS || total < count) abort();
        for (u32 i = 0; i < count; i++) {
            if (!checks[i].id || !checks[i].name.len) abort();
            if (checks[i].state != hosting_check_state(checks[i].status, checks[i].conclusion))
                abort();
            one_line(checks[i].name), one_line(checks[i].status), one_line(checks[i].conclusion);
            web(checks[i].url);
        }
        HostCheckSummary s = hosting_check_summary(checks, count);
        if (s.passed + s.failed + s.pending + s.skipped != count) abort();
        if (!hosting_check_summary_text(arena, s).len) abort();
    } else if (count || total || checks) {
        abort();
    }

    HostComment *comments, comment;
    if (github_parse_comments(arena, text, &comments, &count, &error)) {
        if (count > HOST_MAX_COMMENTS) abort();
        for (u32 i = 0; i < count; i++) check_comment(&comments[i]);
        HostThread *threads;
        u32 n = hosting_threads(arena, comments, count, &threads), held = 0;
        if (n > count) abort();
        for (u32 t = 0; t < n; t++) {
            if (!threads[t].count) abort();
            for (u32 k = 0; k < threads[t].count; k++) {
                const HostComment *c = threads[t].comments[k];
                if (c < comments || c >= comments + count) abort();
                // Within a thread the comments keep the order they came in.
                if (k && c <= threads[t].comments[k - 1]) abort();
            }
            held += threads[t].count;
        }
        if (held != count) abort();
    } else if (count || comments) {
        abort();
    }
    if (github_parse_comment(arena, text, &comment, &error))
        check_comment(&comment);
    else if (comment.id)
        abort();

    HostNote *notes, note;
    if (github_parse_notes(arena, text, &notes, &count, &error)) {
        if (count > HOST_MAX_COMMENTS) abort();
        for (u32 i = 0; i < count; i++) check_note(&notes[i]);
    } else if (count || notes) {
        abort();
    }
    if (github_parse_note(arena, text, &note, &error))
        check_note(&note);
    else if (note.id)
        abort();

    HostThreadState *states;
    Str next, node;
    if (github_parse_thread_states(arena, text, &states, &count, &next, &error)) {
        if (count > HOST_MAX_COMMENTS || next.len > HOST_MAX_NAME) abort();
        for (u32 i = 0; i < count; i++) {
            if (!states[i].node_id.len) abort();
            one_line(states[i].node_id);
        }
    } else if (count || next.len) {
        abort();
    }
    HostFileView *files;
    if (github_parse_viewed(arena, text, &files, &count, &node, &next, &error)) {
        if (count > HOST_MAX_FILES || next.len > HOST_MAX_NAME) abort();
        one_line(node);
        for (u32 i = 0; i < count; i++) {
            if (!files[i].path.len) abort();
            one_line(files[i].path);
        }
    } else if (count || next.len || node.len) {
        abort();
    }
    u64 id;
    if (github_parse_review(arena, text, &id, &error) != (id != 0)) abort();
    github_parse_done(arena, text, &error);

    // The first bytes as a token the message must not repeat.
    Str token = str_sub(text, 0, MIN(size, (usize)8));
    Str message = hosting_error_message(arena, 500, text, token);
    if (!message.len || message.len > 300 || str_find_char(message, '\n') != STR_NPOS) abort();
    // Unless it is part of the words every message is made of.
    if (token.len == 8 && str_find(message, token) != STR_NPOS &&
        str_find(S("500: (message withheld) status 500"), token) == STR_NPOS)
        abort();

    Str clean = hosting_log_clean(arena, text);
    if (clean.len > size) abort();
    for (usize i = 0; i < clean.len; i++)
        if (clean.ptr[i] == 0x1b || clean.ptr[i] == '\r') abort();

    HostLogRef *refs;
    u32 n = hosting_log_refs(arena, text, &refs);
    if (n > HOST_MAX_LOG_REFS) abort();
    for (u32 i = 0; i < n; i++) {
        const HostLogRef *r = &refs[i];
        if (r->start >= r->end || r->end > size || !r->line || !r->path.len) abort();
        if (i && r->start < refs[i - 1].end) abort();
        if (r->path.ptr < text.ptr + r->start || r->path.ptr + r->path.len >= text.ptr + r->end)
            abort();
    }

    HostRemote remote, again;
    if (hosting_remote_parse(arena, text, &remote)) {
        if (!remote.host.len || !remote.owner.len || !remote.repo.len) abort();
        for (int form = HOST_REMOTE_HTTPS; form <= HOST_REMOTE_SSH; form++) {
            Str url = hosting_remote_url(arena, &remote, (HostRemoteForm)form);
            if (!hosting_remote_parse(arena, url, &again)) abort();
            if (!str_eq(again.host, remote.host) || !str_eq(again.owner, remote.owner) ||
                !str_eq(again.repo, remote.repo))
                abort();
        }
        // What was accepted makes requests that can be sent, to the API of its service; GitHub
        // and Bitbucket refuse an owner with groups.
        bool groups = str_find_char(remote.owner, '/') != STR_NPOS;
        for (u32 p = 0; p < HOST_PROVIDER_COUNT; p++) {
            HostClient c = {.provider = (HostProvider)p,
                            .api_base = hosting_api_base(arena, (HostProvider)p, remote.host),
                            .owner = remote.owner,
                            .repo = remote.repo};
            HostRequest req;
            bool made = p == HOST_GITHUB   ? github_req_pulls(arena, &c, 1, &req)
                        : p == HOST_GITLAB ? gitlab_req_pulls(arena, &c, 1, &req)
                                           : bitbucket_req_pulls(arena, &c, 1, &req);
            bool can = c.api_base.len && (p == HOST_GITLAB || !groups);
            if (made != can || (made && !hosting_token_allowed(req.url, c.api_base))) abort();
        }
        Str page = hosting_compare_url(arena, &remote, S("main"), S("a b"));
        if (!str_starts_with(page, S("https://")) || str_find_char(page, ' ') != STR_NPOS) abort();
    } else if (remote.host.len || remote.owner.len || remote.repo.len) {
        abort();
    }

    i64 when;
    if (hosting_time_parse(text, &when)) {
        if (when < -86400) abort();
    } else if (when) {
        abort();
    }
    hosting_token_allowed(text, S("https://api.github.com"));
    check_gitlab(arena, text);
    check_bitbucket(arena, text);
}

// --- text made from the bytes -------------------------------------------------------------

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static const char *const k_keys[] = {
    "number",
    "head",
    "ref",
    "sha",
    "title",
    "user",
    "login",
    "base",
    "node_id",
    "html_url",
    "body",
    "draft",
    "updated_at",
    "id",
    "requested_reviewers",
    "check_runs",
    "total_count",
    "name",
    "status",
    "conclusion",
    "started_at",
    "completed_at",
    "app",
    "slug",
    "path",
    "line",
    "start_line",
    "side",
    "created_at",
    "commit_id",
    "in_reply_to_id",
    "data",
    "errors",
    "message",
    "repository",
    "pullRequest",
    "reviewThreads",
    "files",
    "nodes",
    "pageInfo",
    "hasNextPage",
    "endCursor",
    "isResolved",
    "comments",
    "databaseId",
    "viewerViewedState",
    // GitLab
    "iid",
    "source_branch",
    "target_branch",
    "author",
    "username",
    "web_url",
    "description",
    "reviewers",
    "diff_refs",
    "base_sha",
    "start_sha",
    "head_sha",
    "allow_failure",
    "finished_at",
    "notes",
    "system",
    "resolvable",
    "resolved",
    "position",
    "new_path",
    "old_path",
    "new_line",
    "old_line",
    "line_range",
    "start",
    "diff",
    // Bitbucket
    "values",
    "next",
    "source",
    "destination",
    "branch",
    "commit",
    "hash",
    "nickname",
    "links",
    "html",
    "href",
    "updated_on",
    "created_on",
    "state",
    "result",
    "uuid",
    "key",
    "url",
    "content",
    "raw",
    "inline",
    "to",
    "from",
    "outdated",
    "parent",
    "deleted",
    "pending",
    "resolution",
    "started_on",
    "completed_on",
};

static const char *const k_strings[] = {
    "",
    "ada",
    "main",
    "completed",
    "success",
    "failure",
    "skipped",
    "queued",
    "LEFT",
    "RIGHT",
    "VIEWED",
    "DISMISSED",
    "PRRT_a",
    "c2",
    "src/a.c",
    "a\\nb\\u0001\\u007f",
    "github-actions",
    "2026-12-10T09:30:00Z",
    "2026-02-30T09:30:00+25:00",
    "https://example.com/x",
    "javascript:alert(1)",
    "\\ud83d\\ude42\\u00e9",
    "b2b2b2b2b2b2b2b2",
    "opened",
    "failed",
    "canceled",
    "manual",
    "running",
    "SUCCESSFUL",
    "FAILED",
    "INPROGRESS",
    "COMPLETED",
    "NOT_RUN",
    "{1-2}",
    "{ab-cd}",
    "https://bitbucket.org/a/b/pipelines/results/3",
    "@@ -1,3 +1,4 @@\n a\n-b\n+c\n+d\n e\n",
};

static void put(ByteBuf *out, const char *s) {
    array_append(out, (const u8 *)s, strlen(s));
}

static void gen_value(Bytes *b, ByteBuf *out, u32 depth) {
    u8 kind = next(b);
    char number[40];
    switch (depth ? kind % 8 : 2 + kind % 6) {
    case 0:
    case 1: {
        put(out, "{");
        u32 n = next(b) % 8;
        for (u32 i = 0; i < n; i++) {
            if (i) put(out, ",");
            put(out, "\"");
            put(out, k_keys[next(b) % ARRAY_LEN(k_keys)]);
            put(out, "\":");
            gen_value(b, out, depth - 1);
        }
        put(out, "}");
        break;
    }
    case 2:
        if (depth) {
            put(out, "[");
            u32 n = next(b) % 5;
            for (u32 i = 0; i < n; i++) {
                if (i) put(out, ",");
                gen_value(b, out, depth - 1);
            }
            put(out, "]");
            break;
        }
        // fallthrough
    case 3:
    case 4:
        put(out, "\"");
        put(out, k_strings[next(b) % ARRAY_LEN(k_strings)]);
        put(out, "\"");
        break;
    case 5: {
        static const char *const k_numbers[] = {"0",
                                                "1",
                                                "15",
                                                "-3",
                                                "1.5",
                                                "4294967295",
                                                "4294967296",
                                                "100000001",
                                                "9007199254740992",
                                                "9007199254740994",
                                                "1e300",
                                                "501"};
        if (kind & 0x80)
            snprintf(number, sizeof number, "%u", (u32)next(b) % 16 + 500);
        else
            snprintf(number, sizeof number, "%s", k_numbers[next(b) % ARRAY_LEN(k_numbers)]);
        put(out, number);
        break;
    }
    case 6:
        put(out, kind & 0x80 ? "true" : "false");
        break;
    default:
        put(out, "null");
        break;
    }
}

static const char *const k_pieces[] = {
    "src/a.c",  "a.c",      ":",        "12",    " ",    "\n",         "./",
    "https://", "ssh://",   "10:15:02", "1.2.3", "/",    ".",          "x",
    "@",        "-",        "0",        "git@",  "::",   "~",          "+",
    "_",        "(",        "T",        "Z",     ".git", "github.com", "2026-12-10T09:30:00",
    "\xc3\xa9", "\x1b[31m",
};

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(MB(1));
    check(arena, (Str){(const char *)data, size});

    // JSON with the keys and the values the service uses, then the same damaged.
    Bytes b = {data, size, 0};
    ByteBuf out = {0};
    gen_value(&b, &out, 6);
    check(arena, (Str){(const char *)out.items, out.len});
    for (u32 i = next(&b) % 3; i && out.len; i--)
        out.items[(next(&b) | (usize)next(&b) << 8) % out.len] = next(&b);
    check(arena, (Str){(const char *)out.items, out.len});

    // Text made of what paths, times, URLs and remotes are made of.
    array_clear(&out);
    while (b.at < b.n && out.len < 4096) put(&out, k_pieces[next(&b) % ARRAY_LEN(k_pieces)]);
    check(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    arena_free(arena);
    return 0;
}
