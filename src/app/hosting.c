// app/hosting: the service the repository is hosted on (GitHub, GitLab or Bitbucket), as the
// editor shows it: the list of pull requests (merge requests), one of them opened in the review
// with its threads and its "viewed" marks, the review sent back, the checks of a commit and the
// log of one that failed.
//
// Nothing is asked of any service when git.hosting is "none". Every request runs on the pool
// with a client of its own: the remote "origin" says which repository and, by its host, which
// service (git.hosting for a host that is none of the public ones); the token comes from the
// environment or the service's command-line program and is kept nowhere. What the service
// answers is untrusted (net/hosting.h bounds and checks it); the names it gives reach git only
// as refs under refs/, and a file named by a log is opened only when it is one of the project.
#include "app/app.h"
#include "net/hosting.h"
#include "workspace/git.h"
#include "workspace/review.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct KnownFile {
    char *path;
    bool viewed;
} KnownFile;

typedef struct KnownThread {
    u64 id; // of the comment that starts it
    char node[160];
    bool resolved;
} KnownThread;

struct Hosting {
    u32 pending;           // requests out
    HostProvider provider; // of the last answer: what the menus and messages name
    // The lists a picker shows, each in the arena of the answer it came in.
    Arena *pulls_arena, *checks_arena;
    HostPull *pulls;
    u32 pull_count;
    HostCheck *checks;
    u32 check_count;
    char login[128];
    // The pull request under review.
    u32 number;
    char spec[256];
    // The review was opened as a branch, not from the list: what is sent from it is checked
    // first against the pull request's commits.
    bool linked;
    char title[200];
    char author[128];
    char url[512]; // its page, for a browser
    bool draft;
    bool connecting;        // "Connect" was pressed: a failure now says why
    char connect_host[128]; // where the last question found no token
    char head_ref[200];
    char base_ref[200];
    char head_sha[80];
    char node[160];
    char checks_text[96];
    char *body;             // its description, NULL when not known
    char *summary;          // what Submit Review proposes as its summary, NULL for nothing
    Array(KnownFile) files; // as the service has them
    Array(KnownThread) threads;
    u32 outdated; // threads on lines that are gone
    // What an answer brought and the review has not been given yet: it waits for the files.
    Arena *detail_arena;
    HostFileView *detail_files;
    u32 detail_file_count;
    HostThread *detail_threads;
    u32 detail_thread_count;
    HostNote *notes; // its conversation, in the detail arena
    u32 note_count;
    bool detail_due, have_files, have_threads;
    bool marking;      // a viewed mark is on its way
    u64 marks_seen;    // the review's marks as last compared with the service's
    u8 event;          // of the review being sent
    OpenDoc *log_doc;  // a check's log
    char log_job[160]; // what the service names its job by; empty: none
    char log_name[200];
};

typedef enum JobKind {
    JOB_PULLS,
    JOB_OPEN,
    JOB_FIND,
    JOB_REFRESH,
    JOB_SET_VIEWED,
    JOB_REPLY,
    JOB_RESOLVE,
    JOB_SUBMIT,
    JOB_NOTE, // a comment on the pull request itself
    JOB_CHECKS,
    JOB_LOG,
    JOB_RERUN,
} JobKind;

typedef struct HostJob {
    App *app;
    Arena *arena;
    u64 generation;
    JobKind kind;
    char *dir;
    Str api;               // from the settings; empty: the service's own
    u8 other_hosts;        // GitHosting: the service of a host that is not a public one
    HostProvider provider; // the service asked, once the remote is known
    bool cli;
    bool scripted; // a hidden window or a test: only a service on this machine is asked
    bool mute;     // a scripted run with no scripted service: no token is looked for
    bool no_token; // it failed for want of a token; `host` is where one is needed
    Str host;
    // What is asked.
    u32 number;
    Str sha, path, node, body, name, job;
    u64 id;
    bool on;
    HostReview review;
    u64 *sent;
    u32 sent_count;
    // JOB_FIND: the branch reviewed and what it is compared with. JOB_SUBMIT of a review
    // opened as a branch: its spec, the files commented on, and whether a comment is on
    // removed lines.
    Str branch, older, review_spec;
    bool check_link, old_lines;
    Str *paths;
    u32 path_count;
    // What came.
    bool ok;
    Str error, note;
    Str login;
    HostPull *pulls;
    u32 pull_count;
    HostPull pull;
    Str spec;
    HostFileView *files;
    u32 file_count;
    Str pull_node;
    HostThread *threads;
    u32 thread_count;
    HostNote *notes;
    u32 note_count;
    bool have_files, have_threads, have_checks;
    HostCheck *checks;
    u32 check_count;
    Str log;
    bool truncated;
} HostJob;

// Moves when the project closes: an answer to a question of the project before is dropped.

static bool configured(App *app) {
    return app->settings.git.hosting != GIT_HOSTING_NONE;
}

static struct Hosting *state(App *app) {
    if (!app->hosting) {
        app->hosting = calloc(1, sizeof *app->hosting);
        ASSERT(app->hosting);
    }
    return app->hosting;
}

// Whether the review open now is the pull request's.
static bool reviewing(App *app) {
    struct Hosting *h = app->hosting;
    const char *spec = h && h->number ? review_spec(app) : NULL;
    return spec && !strcmp(spec, h->spec);
}

static void copy_str(char *out, usize cap, Str s) {
    snprintf(out, cap, "%.*s", (int)MIN(s.len, cap - 1), s.ptr ? s.ptr : "");
}

// --- the worker -----------------------------------------------------------------------------

static bool is_hex(Str s) {
    if (s.len < 7 || s.len > 64) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

// A branch as the service names it, safe as the end of "refs/heads/": no blanks or control
// characters, nothing git reads as a range or a revision suffix.
static bool is_branch(Str s) {
    if (!s.len || s.len > 200 || s.ptr[0] == '-' || s.ptr[0] == '/') return false;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        if (c <= ' ' || c == 0x7f || strchr("~^:?*[\\@{", c)) return false;
        if (c == '.' && i + 1 < s.len && s.ptr[i + 1] == '.') return false;
    }
    return true;
}

static bool client_make(HostJob *j, HostClient *c) {
    GitResult r = git_run(j->arena, j->dir,
                          (const char *const[]){"config", "--get", "remote.origin.url", NULL});
    HostRemote remote;
    if (r.code != 0 || !hosting_remote_parse(j->arena, r.out, &remote)) {
        j->error = S("the remote \"origin\" does not name a repository of the hosting service");
        return false;
    }
    HostProvider other = j->other_hosts == GIT_HOSTING_GITLAB ? HOST_GITLAB : HOST_GITHUB;
    j->provider = hosting_provider(remote.host, other);
    const HostService *service = hosting_service(j->provider);
    Str api = j->api;
    while (api.len && api.ptr[api.len - 1] == '/') api.len--;
    if (!api.len) api = hosting_api_base(j->arena, j->provider, remote.host);
    HostTokenSource src = {.provider = j->provider, .use_cli = j->cli, .host = remote.host};
    Str token;
    j->host = remote.host;
    // A scripted run talks to a stand-in on this machine or to nobody.
    bool local =
        str_starts_with(api, S("http://127.0.0.1")) || str_starts_with(api, S("http://localhost"));
    if (j->mute || (j->scripted && !local)) {
        j->no_token = true;
        j->error = str_fmt(j->arena, "no token: set %s", service->env);
        return false;
    }
    if (!hosting_token(j->arena, &src, &token, &j->error)) {
        j->no_token = true;
        return false;
    }
    *c = (HostClient){.provider = j->provider,
                      .api_base = api,
                      .token = token,
                      .owner = remote.owner,
                      .repo = remote.repo};
    return true;
}

static bool rev_parse(HostJob *j, const char *rev, Str *out) {
    GitResult r = git_run(j->arena, j->dir,
                          (const char *const[]){"rev-parse", "--verify", "--quiet", rev, NULL});
    if (r.code != 0) return false;
    if (out) *out = str_trim(r.out);
    return true;
}

// The viewed marks, the threads and the checks of a pull request. One that fails leaves a
// note and the others are still shown.
static void load_details(HostJob *j, const HostClient *c) {
    Str error = S("");
    // A service that keeps no viewed marks leaves them to the review, here.
    if (hosting_service(c->provider)->viewed) {
        j->have_files = hosting_fetch_viewed(j->arena, c, j->number, &j->files, &j->file_count,
                                             &j->pull_node, &error);
        if (!j->have_files) j->note = error;
    }
    j->have_threads =
        hosting_fetch_threads(j->arena, c, j->number, &j->threads, &j->thread_count, &error);
    if (!j->have_threads && !j->note.len) j->note = error;
    // The conversation is only shown: without it the review is still whole.
    if (!hosting_fetch_notes(j->arena, c, j->number, &j->notes, &j->note_count, &error))
        j->note_count = 0;
    j->have_checks = is_hex(j->sha) &&
                     hosting_fetch_checks(j->arena, c, j->sha, &j->checks, &j->check_count, &error);
    if (!j->have_checks && !j->note.len) j->note = error;
}

// The commit a pull request is at, here: as the service names it when the repository has it,
// else fetched from where the remote keeps it: refs/pull/N/head on GitHub,
// refs/merge-requests/N/head on GitLab, the branch itself on Bitbucket, which keeps no ref of
// its own (a branch of a fork is not fetched).
static bool pull_head(HostJob *j, u32 number, Str sha, Str branch, Str *head) {
    *head = S("");
    if (is_hex(sha))
        rev_parse(j, str_cstr(j->arena, str_fmt(j->arena, "%.*s^{commit}", STR_ARG(sha))), head);
    if (head->len) return true;
    Str where = j->provider == HOST_GITLAB
                    ? str_fmt(j->arena, "refs/merge-requests/%u/head", number)
                : j->provider == HOST_BITBUCKET && is_branch(branch)
                    ? str_fmt(j->arena, "refs/heads/%.*s", STR_ARG(branch))
                    : str_fmt(j->arena, "refs/pull/%u/head", number);
    const char *ref = str_cstr(j->arena, where);
    GitResult r =
        git_run(j->arena, j->dir, (const char *const[]){"fetch", "--quiet", "origin", ref, NULL});
    if (r.code == 0 && rev_parse(j, "FETCH_HEAD^{commit}", head)) return true;
    Str why = str_trim(r.err);
    why = str_sub(why, 0, MIN(str_find_char(why, '\n'), why.len));
    j->error = str_fmt(j->arena, "the commits of #%u cannot be fetched: %.*s", number,
                       (int)MIN(why.len, 160), why.ptr);
    return false;
}

// The base branch of a pull request as a ref here: origin's, else a local one.
static bool pull_base(HostJob *j, Str base_ref, Str *out) {
    if (!is_branch(base_ref)) {
        j->error = S("the service names a base branch that is not one");
        return false;
    }
    Str remote = str_fmt(j->arena, "origin/%.*s", STR_ARG(base_ref));
    if (rev_parse(j, str_cstr(j->arena, str_fmt(j->arena, "refs/remotes/%.*s", STR_ARG(remote))),
                  NULL)) {
        *out = remote;
        return true;
    }
    if (rev_parse(j, str_cstr(j->arena, str_fmt(j->arena, "refs/heads/%.*s", STR_ARG(base_ref))),
                  NULL)) {
        *out = base_ref;
        return true;
    }
    j->error =
        str_fmt(j->arena, "the base branch %.*s is not here: fetch it first", STR_ARG(base_ref));
    return false;
}

static bool open_work(HostJob *j, const HostClient *c) {
    if (!hosting_fetch_pull(j->arena, c, j->number, &j->pull, &j->error)) return false;
    Str head;
    if (!pull_head(j, j->number, j->pull.head_sha, j->pull.head_ref, &head)) return false;
    Str base;
    if (!pull_base(j, j->pull.base_ref, &base)) return false;
    j->spec = str_fmt(j->arena, "%.*s...%.*s", STR_ARG(base), STR_ARG(head));
    j->sha = j->pull.head_sha;
    load_details(j, c);
    return true;
}

// The open pull request of a branch: the one whose head is that branch, and of several the
// one into the branch it is compared with. None is not a failure.
static bool find_work(HostJob *j, const HostClient *c) {
    HostPull *pulls;
    u32 n;
    if (!hosting_fetch_pulls(j->arena, c, &pulls, &n, &j->error)) return false;
    const HostPull *found = NULL;
    for (u32 i = 0; i < n; i++) {
        if (!str_eq(pulls[i].head_ref, j->branch)) continue;
        Str older = j->older;
        if (str_starts_with(older, S("origin/"))) older = str_sub(older, 7, older.len);
        if (!found || str_eq(pulls[i].base_ref, older)) found = &pulls[i];
    }
    if (!found) return true;
    j->pull = *found;
    j->number = found->number;
    j->sha = found->head_sha;
    load_details(j, c);
    return true;
}

// Before a review opened as a branch is sent: its lines have to be the pull request's, or the
// comments would land on other lines there. The newer side is the pull request's commit, with
// nothing changed in the files commented on; a comment on removed lines also needs the older
// side to be where the pull request parted from its base.
static bool link_check(HostJob *j) {
    ReviewBase base;
    ReviewSides sides;
    Str head, here;
    if (!review_base_parse(j->review_spec, &base) ||
        !review_resolve(j->arena, j->dir, &base, &sides, &j->error))
        return false;
    if (!pull_head(j, j->number, j->sha, j->branch, &head)) return false;
    bool tree = !sides.new_rev[0];
    if (!rev_parse(j, tree ? "HEAD^{commit}" : sides.new_rev, &here)) {
        j->error = S("the newer side of the review is not a commit");
        return false;
    }
    if (!str_eq(here, head)) {
        j->error = str_fmt(j->arena,
                           "%.*s is at %.7s here and at %.7s in #%u: push it, or pull, then "
                           "submit",
                           STR_ARG(j->branch), here.ptr, head.ptr, j->number);
        return false;
    }
    for (u32 i = 0; tree && i < j->path_count; i++) {
        GitResult r = git_run(j->arena, j->dir,
                              (const char *const[]){"status", "--porcelain", "--",
                                                    str_cstr(j->arena, j->paths[i]), NULL});
        if (r.code != 0 || str_trim(r.out).len) {
            j->error = str_fmt(j->arena,
                               "%.*s has changes that are not in #%u: commit and push them, "
                               "then submit",
                               STR_ARG(j->paths[i]), j->number);
            return false;
        }
    }
    if (j->old_lines) {
        Str into, parted;
        if (!pull_base(j, j->older, &into)) return false;
        GitResult r = git_run(j->arena, j->dir,
                              (const char *const[]){"merge-base", str_cstr(j->arena, into),
                                                    str_cstr(j->arena, head), NULL});
        parted = str_trim(r.out);
        if (r.code != 0 || !rev_parse(j, sides.old_rev, &here) || !str_eq(parted, here)) {
            j->error = str_fmt(j->arena,
                               "the review's older side is not where #%u parted from %.*s: "
                               "compare with %.*s to comment on removed lines",
                               j->number, STR_ARG(into), STR_ARG(into));
            return false;
        }
    }
    return true;
}

static void job_done(void *arg);

static void job_work(void *arg) {
    HostJob *j = arg;
    HostClient c;
    j->ok = client_make(j, &c);
    if (j->ok) {
        switch (j->kind) {
        case JOB_PULLS:
            // Who is asking only sorts the list: without it the list is still one.
            if (!hosting_fetch_user(j->arena, &c, &j->login, &j->error)) j->login = S("");
            j->ok = hosting_fetch_pulls(j->arena, &c, &j->pulls, &j->pull_count, &j->error);
            break;
        case JOB_OPEN:
            j->ok = open_work(j, &c);
            break;
        case JOB_FIND:
            j->ok = find_work(j, &c);
            break;
        case JOB_REFRESH:
            load_details(j, &c);
            break;
        case JOB_SET_VIEWED:
            j->ok = hosting_set_viewed(j->arena, &c, j->node, j->path, j->on, &j->error);
            break;
        case JOB_REPLY: {
            HostComment made;
            j->ok =
                hosting_reply(j->arena, &c, j->number, j->id, j->node, j->body, &made, &j->error);
            break;
        }
        case JOB_RESOLVE:
            j->ok = hosting_resolve_thread(j->arena, &c, j->number, j->node, j->on, &j->error);
            break;
        case JOB_SUBMIT: {
            u64 id;
            if (j->check_link && !(j->ok = link_check(j))) break;
            j->ok = hosting_submit_review(j->arena, &c, j->number, &j->review, &id, &j->error);
            if (j->ok) load_details(j, &c);
            break;
        }
        case JOB_NOTE: {
            HostNote made;
            j->ok = hosting_post_note(j->arena, &c, j->number, j->body, &made, &j->error);
            if (j->ok) load_details(j, &c);
            break;
        }
        case JOB_CHECKS:
            if (!j->sha.len && !rev_parse(j, "HEAD^{commit}", &j->sha)) {
                j->ok = false;
                j->error = S("there is no commit to ask the checks of");
                break;
            }
            j->ok =
                hosting_fetch_checks(j->arena, &c, j->sha, &j->checks, &j->check_count, &j->error);
            break;
        case JOB_LOG: {
            Str raw;
            j->ok = hosting_fetch_job_log(j->arena, &c, j->job, &raw, &j->truncated, &j->error);
            if (j->ok) j->log = hosting_log_clean(j->arena, raw);
            break;
        }
        case JOB_RERUN:
            j->ok = hosting_rerun_job(j->arena, &c, j->job, &j->error);
            break;
        }
    }
    pool_post_main(j->app->pool, job_done, j);
}

static HostJob *job_new(App *app, JobKind kind) {
    HostJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->kind = kind;
    j->generation = app->hosting_generation;
    j->dir = str_cstr(j->arena, str_from_cstr(app->git.repo ? app->git.top : git_folder(app)));
    j->api = str_dup(j->arena, str_from_cstr(app->settings.git.hosting_api));
    j->other_hosts = app->settings.git.hosting;
    // The tests have a token in the environment and no program to ask.
    j->cli = getenv("WYE_TEST_GITHUB") == NULL;
    // A hidden window is a scripted run: it asks nothing of the person's own account.
    j->scripted = app->opt.hidden || app->opt.test;
    j->mute = j->cli && j->scripted;
    return j;
}

static void job_start(HostJob *j) {
    state(j->app)->pending++;
    pool_submit_named(j->app->pool, "Hosting", job_work, j);
}

// The service's word for it, as the last answer named the service.
static const char *pull_noun(const App *app) {
    return hosting_service(app->hosting ? app->hosting->provider : HOST_GITHUB)->pull;
}

static void not_reviewing(App *app) {
    app_set_status(app, "open a %s in the review first (hosting-pull-requests)", pull_noun(app));
}

// Whether a question may be asked at all; says why not.
static bool ready(App *app) {
    if (!configured(app)) {
        app_set_status(app, "no hosting service is asked: set git.hosting to \"github\" or "
                            "\"gitlab\" in the settings");
        return false;
    }
    if (!app->git.repo) {
        app_set_status(app, "this folder is not in a git repository");
        return false;
    }
    return true;
}

// --- what the review is given -----------------------------------------------------------------

static KnownFile *known_file(struct Hosting *h, Str path) {
    for (usize i = 0; i < h->files.len; i++)
        if (str_eq(str_from_cstr(h->files.items[i].path), path)) return &h->files.items[i];
    return NULL;
}

static void forget_files(struct Hosting *h) {
    for (usize i = 0; i < h->files.len; i++) free(h->files.items[i].path);
    array_clear(&h->files);
}

// The marks of the service: a file viewed there is read here, and one whose mark was taken
// away there since the last answer is not read here either.
static void apply_files(App *app) {
    struct Hosting *h = app->hosting;
    for (u32 i = 0; i < h->detail_file_count; i++) {
        const HostFileView *f = &h->detail_files[i];
        bool viewed = f->state == HOST_VIEWED;
        KnownFile *k = known_file(h, f->path);
        if (viewed)
            review_mark_path_reviewed(app, f->path, true);
        else if (k && k->viewed)
            review_mark_path_reviewed(app, f->path, false);
        if (k) {
            k->viewed = viewed;
        } else {
            KnownFile made = {.path = calloc(1, f->path.len + 1), .viewed = viewed};
            ASSERT(made.path);
            memcpy(made.path, f->path.ptr, f->path.len);
            array_push(&h->files, made);
        }
    }
    h->marks_seen = 0; // compared again: what is read here and not there is sent
}

static void apply_threads(App *app) {
    struct Hosting *h = app->hosting;
    ArenaMark scratch = scratch_begin(NULL);
    ReviewComment *list = arena_alloc_n(scratch.arena, ReviewComment, h->detail_thread_count + 1);
    u32 n = 0;
    array_clear(&h->threads);
    h->outdated = 0;
    for (u32 i = 0; i < h->detail_thread_count; i++) {
        const HostThread *t = &h->detail_threads[i];
        if (!t->count) continue;
        const HostComment *first = t->comments[0];
        KnownThread known = {.id = first->id, .resolved = t->resolved};
        copy_str(known.node, sizeof known.node, t->node_id);
        array_push(&h->threads, known);
        if (!first->line) { // the lines it was made on are gone
            h->outdated++;
            continue;
        }
        u32 start =
            first->start_line && first->start_line < first->line ? first->start_line : first->line;
        ReviewComment c = {.path = first->path,
                           .old_side = first->side == HOST_SIDE_LEFT,
                           .first = start - 1,
                           .last = first->line - 1,
                           .author = first->author,
                           .text = first->body,
                           .time = first->created,
                           .resolved = t->resolved,
                           .host = first->id};
        if (t->count > 1) {
            c.replies = arena_alloc_n(scratch.arena, ReviewReply, t->count - 1);
            for (u32 k = 1; k < t->count; k++)
                c.replies[c.reply_count++] = (ReviewReply){
                    t->comments[k]->author, t->comments[k]->body, t->comments[k]->created};
        }
        list[n++] = c;
    }
    u32 shown = review_set_host_threads(app, list, n);
    h->outdated += n - shown;
    scratch_end(scratch);
}

// Gives the review what the last answer brought, once the review is the pull request's and
// has its files.
static void apply_details(App *app) {
    struct Hosting *h = app->hosting;
    if (!h || !h->detail_due || !reviewing(app)) return;
    h->detail_due = false;
    if (h->have_files) apply_files(app);
    if (h->have_threads) apply_threads(app);
    if (h->outdated)
        app_set_status(app, "#%u: %u thread%s on lines that are gone %s not shown", h->number,
                       h->outdated, h->outdated == 1 ? "" : "s", h->outdated == 1 ? "is" : "are");
    app->dirty = true;
}

static void take_details(App *app, HostJob *j);

// A review of a branch, opened from the bar or the menus rather than from the list, asks
// whether that branch has an open pull request: it then becomes the pull request's review.
// Asked when a review is opened (the first time its files are listed); nothing is asked
// when no service is set.
static void find_pull(App *app) {
    const char *spec = review_spec(app);
    if (!spec || !configured(app) || !app->git.repo) return;
    // The branch below is that of the repository git looks at, which must be the review's.
    const char *top = review_top(app);
    if (!top || strcmp(top, app->git.top)) return;
    struct Hosting *h = state(app);
    if (h->number && !strcmp(spec, h->spec)) return;
    ReviewBase base;
    char newer[200], older[200];
    if (!review_base_parse(str_from_cstr(spec), &base)) return;
    // The working tree against a branch is the current branch's change; one commit, the last
    // commit or the index is no pull request's.
    if (base.kind == REVIEW_MERGE_BASE) {
        Str branch = app->git.status.branch;
        snprintf(newer, sizeof newer, "%.*s", (int)MIN(branch.len, sizeof newer - 1),
                 branch.ptr ? branch.ptr : "");
        snprintf(older, sizeof older, "%s", base.a);
    } else if (base.kind == REVIEW_RANGE) {
        review_base_sides(&base, newer, sizeof newer, older, sizeof older);
    } else {
        return;
    }
    if (!is_branch(str_from_cstr(newer)) || is_hex(str_from_cstr(newer))) return;
    HostJob *j = job_new(app, JOB_FIND);
    j->spec = str_dup(j->arena, str_from_cstr(spec));
    j->branch = str_dup(j->arena, str_from_cstr(newer));
    j->older = str_dup(j->arena, str_from_cstr(older));
    job_start(j);
}

void hosting_review_listed(App *app) {
    find_pull(app);
    apply_details(app);
}

// The pull request of the branch under review: the review stays as it was opened, and gets
// the pull request's threads, viewed marks, checks and Submit Review.
static void found(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    const char *spec = review_spec(app);
    if (!j->number || !spec || !str_eq(str_from_cstr(spec), j->spec)) return;
    if (h->number != j->number || strcmp(h->spec, spec) != 0) {
        forget_files(h);
        array_clear(&h->threads);
        h->checks_text[0] = 0;
    }
    h->number = j->number;
    h->linked = true;
    copy_str(h->spec, sizeof h->spec, j->spec);
    copy_str(h->title, sizeof h->title, j->pull.title);
    copy_str(h->author, sizeof h->author, j->pull.author);
    copy_str(h->url, sizeof h->url, j->pull.url);
    h->draft = j->pull.draft;
    copy_str(h->head_sha, sizeof h->head_sha, j->pull.head_sha);
    copy_str(h->head_ref, sizeof h->head_ref, j->pull.head_ref);
    copy_str(h->base_ref, sizeof h->base_ref, j->pull.base_ref);
    copy_str(h->node, sizeof h->node, j->pull.node_id);
    take_details(app, j);
    app_set_status(app, "#%u %s is the %s of %s: Submit Review sends there", h->number, h->title,
                   pull_noun(app), h->head_ref);
}

static void take_details(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    if (h->detail_arena) arena_free(h->detail_arena);
    h->detail_arena = j->arena;
    j->arena = NULL;
    h->detail_files = j->files;
    h->detail_file_count = j->file_count;
    h->detail_threads = j->threads;
    h->detail_thread_count = j->thread_count;
    h->notes = j->notes;
    h->note_count = j->note_count;
    h->have_files = j->have_files;
    h->have_threads = j->have_threads;
    h->detail_due = true;
    if (j->have_files && j->pull_node.len) copy_str(h->node, sizeof h->node, j->pull_node);
    if (j->have_checks) {
        Str text = hosting_check_summary_text(h->detail_arena,
                                              hosting_check_summary(j->checks, j->check_count));
        copy_str(h->checks_text, sizeof h->checks_text, text);
    }
    if (j->note.len) app_set_status(app, "hosting: %.*s", (int)MIN(j->note.len, 220), j->note.ptr);
    apply_details(app);
}

// --- the pickers --------------------------------------------------------------------------------

static void ago(i64 t, char *out, usize cap) {
    i64 d = (i64)time(NULL) - t;
    if (t <= 0 || d < 0)
        out[0] = 0;
    else if (d < 3600)
        snprintf(out, cap, "%d min ago", (int)MAX(d / 60, 1));
    else if (d < 86400)
        snprintf(out, cap, "%d h ago", (int)(d / 3600));
    else
        snprintf(out, cap, "%d d ago", (int)MIN(d / 86400, 99999));
}

static void list_ready(App *app) {
    app->win->picker.seen_edits = (usize)-1; // filters the new list with what is typed
    app->dirty = true;
}

static void pull_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    if (!h || !item->icon || item->ref >= h->pull_count) return;
    HostJob *j = job_new(app, JOB_OPEN);
    j->number = h->pulls[item->ref].number;
    app_set_status(app, "opening #%u\xe2\x80\xa6", j->number);
    job_start(j);
}

// Those a review is asked of first, then the person's own, then the rest; drafts say so.
static void pulls_ready(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    if (h->pulls_arena) arena_free(h->pulls_arena);
    h->pulls_arena = j->arena;
    j->arena = NULL;
    h->pulls = j->pulls;
    h->pull_count = j->pull_count;
    copy_str(h->login, sizeof h->login, j->login);
    Picker *p = &app->win->picker;
    char title[120];
    snprintf(title, sizeof title, "Open a %s in the review\xe2\x80\xa6",
             hosting_service(h->provider)->pull);
    picker_open_list(app, title, pull_answer);
    p->two_lines = true;
    array_clear(&p->all);
    static const HostPullKind k_order[] = {HOST_PULL_TO_REVIEW, HOST_PULL_MINE, HOST_PULL_OTHER};
    static const char *const k_names[] = {"to review", "yours", ""};
    for (u32 o = 0; o < ARRAY_LEN(k_order); o++) {
        for (u32 i = 0; i < h->pull_count; i++) {
            const HostPull *pull = &h->pulls[i];
            if (hosting_pull_kind(pull, j->login) != k_order[o]) continue;
            PickItem item = {.ref = i, .icon = UI_BRANCH + 1};
            snprintf(item.label, sizeof item.label, "#%u %.*s", pull->number,
                     (int)MIN(pull->title.len, 280), pull->title.ptr);
            snprintf(item.detail, sizeof item.detail, "%s%s%s", k_names[o],
                     pull->draft && k_names[o][0] ? ", " : "", pull->draft ? "draft" : "");
            char when[32];
            ago(pull->updated, when, sizeof when);
            snprintf(item.sub, sizeof item.sub, "%.*s \xe2\x80\xa2 %.*s \xe2\x86\x92 %.*s%s%s",
                     (int)MIN(pull->author.len, 40), pull->author.ptr,
                     (int)MIN(pull->head_ref.len, 60), pull->head_ref.ptr,
                     (int)MIN(pull->base_ref.len, 40), pull->base_ref.ptr,
                     when[0] ? " \xe2\x80\xa2 " : "", when);
            array_push(&p->all, item);
        }
    }
    list_ready(app);
    if (!h->pull_count)
        app_set_status(app, "there is no open %s", hosting_service(h->provider)->pull);
}

static void opened(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    if (h->number != j->number) {
        forget_files(h);
        array_clear(&h->threads);
        h->checks_text[0] = 0;
        free(h->summary);
        h->summary = NULL;
    }
    h->number = j->number;
    h->linked = false;
    free(h->body);
    h->body = j->pull.body.len ? strndup(j->pull.body.ptr, j->pull.body.len) : NULL;
    copy_str(h->spec, sizeof h->spec, j->spec);
    copy_str(h->title, sizeof h->title, j->pull.title);
    copy_str(h->author, sizeof h->author, j->pull.author);
    copy_str(h->url, sizeof h->url, j->pull.url);
    h->draft = j->pull.draft;
    copy_str(h->head_sha, sizeof h->head_sha, j->pull.head_sha);
    copy_str(h->head_ref, sizeof h->head_ref, j->pull.head_ref);
    copy_str(h->base_ref, sizeof h->base_ref, j->pull.base_ref);
    copy_str(h->node, sizeof h->node, j->pull.node_id);
    // The review gives its files in a later frame, and the details wait for them.
    take_details(app, j);
    ArenaMark scratch = scratch_begin(NULL);
    review_open(app, str_cstr(scratch.arena, str_from_cstr(h->spec)), S(""));
    scratch_end(scratch);
    app_set_status(app, "#%u %s", h->number, h->title);
}

static const char *check_word(HostCheckState s) {
    return s == HOST_CHECK_PASSED    ? "passed"
           : s == HOST_CHECK_FAILED  ? "failed"
           : s == HOST_CHECK_PENDING ? "pending"
                                     : "skipped";
}

static void check_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    if (!h || !item->icon || item->ref >= h->check_count) return;
    const HostCheck *c = &h->checks[item->ref];
    if (!c->job.len) {
        app_set_status(app, "%.*s has no log to show", (int)MIN(c->name.len, 120), c->name.ptr);
        return;
    }
    HostJob *j = job_new(app, JOB_LOG);
    j->job = str_dup(j->arena, c->job);
    j->name = str_dup(j->arena, c->name);
    app_set_status(app, "reading the log of %.*s\xe2\x80\xa6", (int)MIN(c->name.len, 120),
                   c->name.ptr);
    job_start(j);
}

// The checks that failed first, then those still running, then the rest.
static void checks_ready(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    if (h->checks_arena) arena_free(h->checks_arena);
    h->checks_arena = j->arena;
    j->arena = NULL;
    h->checks = j->checks;
    h->check_count = j->check_count;
    Str summary = hosting_check_summary_text(h->checks_arena,
                                             hosting_check_summary(h->checks, h->check_count));
    if (h->number && str_eq(j->sha, str_from_cstr(h->head_sha)))
        copy_str(h->checks_text, sizeof h->checks_text, summary);
    if (!h->check_count) {
        app_set_status(app, "no checks for %.*s", (int)MIN(j->sha.len, 10), j->sha.ptr);
        return;
    }
    Picker *p = &app->win->picker;
    char title[160];
    snprintf(title, sizeof title, "Checks of %.*s: %.*s", (int)MIN(j->sha.len, 10), j->sha.ptr,
             (int)MIN(summary.len, 100), summary.ptr);
    picker_open_list(app, title, check_answer);
    p->two_lines = true;
    array_clear(&p->all);
    static const HostCheckState k_order[] = {HOST_CHECK_FAILED, HOST_CHECK_PENDING,
                                             HOST_CHECK_PASSED, HOST_CHECK_SKIPPED};
    static const u8 k_icons[] = {UI_ERROR, UI_WARNING, UI_CHECK, UI_CHECK};
    for (u32 o = 0; o < ARRAY_LEN(k_order); o++) {
        for (u32 i = 0; i < h->check_count; i++) {
            const HostCheck *c = &h->checks[i];
            if (c->state != k_order[o]) continue;
            PickItem item = {.ref = i, .icon = k_icons[o] + 1};
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(c->name.len, 300),
                     c->name.ptr);
            snprintf(item.detail, sizeof item.detail, "%s", check_word(c->state));
            i64 took = c->started && c->completed >= c->started ? c->completed - c->started : -1;
            if (took >= 0)
                snprintf(item.sub, sizeof item.sub, "%dm %02ds%s", (int)MIN(took / 60, 99999),
                         (int)(took % 60), c->job.len ? " \xe2\x80\xa2 Enter shows its log" : "");
            else
                snprintf(item.sub, sizeof item.sub, "%.*s", (int)MIN(c->status.len, 60),
                         c->status.ptr);
            array_push(&p->all, item);
        }
    }
    list_ready(app);
}

// --- a check's log ------------------------------------------------------------------------------

static bool refuse_log_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "a check's log is read only; Enter opens the file a line names");
    return false;
}

bool hosting_is_log(App *app, const OpenDoc *od) {
    return od && app->hosting && od == app->hosting->log_doc;
}

void hosting_doc_closing(App *app, OpenDoc *od) {
    if (hosting_is_log(app, od)) app->hosting->log_doc = NULL;
}

static void log_ready(App *app, HostJob *j) {
    struct Hosting *h = app->hosting;
    Str all = j->log;
    char title[240];
    snprintf(title, sizeof title, "Check: %.*s", (int)MIN(j->name.len, 200), j->name.ptr);
    OpenDoc *od = h->log_doc;
    if (od) {
        buf_set_edit_filter(od->doc->buf, NULL, NULL);
        Replacement rep = {0, buf_len(od->doc->buf), all};
        app_edit_doc(app, od, &rep, 1);
        free(od->title);
        od->title = strdup(title);
        ASSERT(od->title);
    } else {
        od = h->log_doc = app_add_revision(app, all, title, "check.log");
    }
    buf_set_edit_filter(od->doc->buf, refuse_log_edit, app);
    // The files the log names stand out: they are what Enter opens.
    HostLogRef *refs;
    u32 n = hosting_log_refs(j->arena, all, &refs);
    if (od->token_arena) arena_free(od->token_arena);
    od->token_arena = arena_new(0);
    od->tokens = arena_alloc_n(od->token_arena, LspToken, n + 1);
    for (u32 i = 0; i < n; i++)
        od->tokens[i] = (LspToken){(u32)refs[i].start, (u32)refs[i].end, SYN_function};
    od->token_count = n;
    od->token_edits = buf_text_edit_count(od->doc->buf);
    copy_str(h->log_job, sizeof h->log_job, j->job);
    copy_str(h->log_name, sizeof h->log_name, j->name);
    Tab *t = app_text_tab(app);
    if (!t || t->od != od) app_show_doc(app, od);
    t = app_text_tab(app);
    if (t && t->od == od) {
        // A failure is said at the end: the first file the log names is where to start.
        editor_set_cursor(t->ed, n ? (u32)refs[0].start : 0);
        app->win->focus = FOCUS_EDITOR;
    }
    app_set_status(app, "%s%s: %u place%s named; Enter on a line opens its file",
                   j->truncated ? "the end of the log of " : "the log of ", h->log_name, n,
                   n == 1 ? "" : "s");
}

// The file a reference names, when it is one of the project: the path as written under the
// repository or the project folder, else the longest end of it that is a file there (a log
// names files as the machine that ran it had them). Nothing that climbs out with "..".
static bool project_file(App *app, Str path, Arena *arena, Str *out) {
    for (usize i = 0; i < path.len;) {
        usize end = str_find_char(str_sub(path, i, path.len), '/');
        end = end == STR_NPOS ? path.len : i + end;
        if (str_eq(str_sub(path, i, end), S(".."))) return false;
        i = end + 1;
    }
    const char *roots[] = {app->git.repo ? app->git.top : NULL, git_folder(app)};
    while (path.len) {
        while (path.len && path.ptr[0] == '/') path = str_sub(path, 1, path.len);
        if (!path.len) break;
        for (u32 r = 0; r < ARRAY_LEN(roots); r++) {
            if (!roots[r]) continue;
            Str full = str_fmt(arena, "%s/%.*s", roots[r], STR_ARG(path));
            FileInfo info = os_file_info(str_cstr(arena, full));
            if (info.exists && !info.is_dir) {
                *out = full;
                return true;
            }
        }
        usize slash = str_find_char(path, '/');
        if (slash == STR_NPOS) break;
        path = str_sub(path, slash + 1, path.len);
    }
    return false;
}

static void open_log_line(App *app) {
    Tab *t = app_text_tab(app);
    if (!t || !hosting_is_log(app, t->od)) {
        app_set_status(app, "this is for the log of a check (hosting-checks)");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *rope = buf_text(t->od->doc->buf);
    TextPoint at = rope_offset_to_point(rope, sel_head(editor_primary(t->ed)));
    u32 start = rope_line_start(rope, at.row);
    u32 end = at.row + 1 < rope_line_count(rope) ? rope_line_start(rope, at.row + 1)
                                                 : (u32)rope_len(rope);
    Str line = str_sub(rope_to_str(rope, scratch.arena), start, end);
    HostLogRef *refs;
    u32 n = hosting_log_refs(scratch.arena, line, &refs);
    // The reference under the cursor, else the first of the line.
    const HostLogRef *ref = n ? &refs[0] : NULL;
    for (u32 i = 0; i < n; i++)
        if (at.col >= refs[i].start && at.col <= refs[i].end) ref = &refs[i];
    Str full;
    if (!ref) {
        app_set_status(app, "this line names no file");
    } else if (!project_file(app, ref->path, scratch.arena, &full)) {
        app_set_status(app, "%.*s is not a file of this project", (int)MIN(ref->path.len, 200),
                       ref->path.ptr);
    } else {
        assist_push_place(app);
        Tab *opened_tab = app_open_path(app, str_cstr(scratch.arena, full));
        if (opened_tab && opened_tab->ed) {
            const Rope *text = buf_text(opened_tab->od->doc->buf);
            u32 row = MIN(ref->line - 1, rope_line_count(text) ? rope_line_count(text) - 1 : 0);
            editor_set_cursor(
                opened_tab->ed,
                rope_point_to_offset(text, (TextPoint){row, ref->col ? ref->col - 1 : 0}));
            app->win->focus = FOCUS_EDITOR;
        }
    }
    scratch_end(scratch);
}

static void rerun_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    if (item->ref != 1 || !h || !h->log_job[0] || !ready(app)) return;
    HostJob *j = job_new(app, JOB_RERUN);
    j->job = str_dup(j->arena, str_from_cstr(h->log_job));
    j->name = str_dup(j->arena, str_from_cstr(h->log_name));
    job_start(j);
}

// --- the pull request's menu ---------------------------------------------------------------------

static void menu_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    if (!h || !h->number) return;
    switch (item->ref) {
    case 1:
        act_hosting(app, HOSTING_REFRESH, 0);
        break;
    case 2:
        if (h->url[0] && clipboard_set(str_from_cstr(h->url)))
            app_set_status(app, "link copied");
        else
            app_set_status(app, "the service gave no link to #%u", h->number);
        break;
    case 3:
        if (h->url[0])
            window_open_url(app->win->window, h->url);
        else
            app_set_status(app, "the service gave no link to #%u", h->number);
        break;
    case 4:
        act_hosting(app, HOSTING_CHECKS, 0);
        break;
    default:
        break;
    }
}

// --- sending ------------------------------------------------------------------------------------

static KnownThread *known_thread(struct Hosting *h, u64 id) {
    for (usize i = 0; h && i < h->threads.len; i++)
        if (h->threads.items[i].id == id) return &h->threads.items[i];
    return NULL;
}

void hosting_thread_reply(App *app, u64 thread, Str text) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !ready(app)) return;
    KnownThread *k = known_thread(h, thread);
    HostJob *j = job_new(app, JOB_REPLY);
    j->number = h->number;
    j->id = thread;
    j->node = str_dup(j->arena, str_from_cstr(k ? k->node : ""));
    j->body = str_dup(j->arena, text);
    job_start(j);
}

void hosting_thread_resolve(App *app, u64 thread, bool resolved) {
    KnownThread *k = known_thread(app->hosting, thread);
    if (!k || !k->node[0]) {
        app_set_status(app, "the service did not say how to resolve this thread");
        return;
    }
    if (!ready(app)) return;
    k->resolved = resolved;
    HostJob *j = job_new(app, JOB_RESOLVE);
    j->number = app->hosting->number;
    j->node = str_dup(j->arena, str_from_cstr(k->node));
    j->on = resolved;
    job_start(j);
}

static void summary_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    struct Hosting *h = app->hosting;
    if (!h || !reviewing(app) || !ready(app)) return;
    HostJob *j = job_new(app, JOB_SUBMIT);
    j->number = h->number;
    j->sha = str_dup(j->arena, str_from_cstr(h->head_sha));
    ReviewComment *mine;
    u32 n = review_drafts(app, j->arena, &mine);
    n = MIN(n, HOST_MAX_DRAFTS);
    // A comment with nothing in it is no review.
    if (!n && h->event == HOST_REVIEW_COMMENT && !str_trim(text).len) {
        arena_free(j->arena);
        free(j);
        app_set_status(app, "Nothing to submit yet.");
        return;
    }
    HostDraftComment *drafts = arena_alloc_n(j->arena, HostDraftComment, n + 1);
    j->sent = arena_alloc_n(j->arena, u64, n + 1);
    for (u32 i = 0; i < n; i++) {
        drafts[i] =
            (HostDraftComment){.path = mine[i].path,
                               .body = mine[i].text,
                               .line = mine[i].last + 1,
                               .start_line = mine[i].first < mine[i].last ? mine[i].first + 1 : 0,
                               .side = mine[i].old_side ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT};
        j->sent[i] = mine[i].id;
    }
    j->sent_count = n;
    if (h->linked) {
        j->check_link = true;
        j->review_spec = str_dup(j->arena, str_from_cstr(h->spec));
        j->branch = str_dup(j->arena, str_from_cstr(h->head_ref));
        j->older = str_dup(j->arena, str_from_cstr(h->base_ref));
        j->paths = arena_alloc_n(j->arena, Str, n + 1);
        for (u32 i = 0; i < n; i++) {
            j->paths[j->path_count++] = mine[i].path;
            j->old_lines |= mine[i].old_side;
        }
    }
    j->review = (HostReview){.commit_id = j->sha,
                             .body = str_dup(j->arena, str_trim(text)),
                             .event = (HostReviewEvent)h->event,
                             .comments = drafts,
                             .comment_count = n};
    // It was offered in the field: what was sent is what the person kept of it.
    free(h->summary);
    h->summary = NULL;
    app_set_status(app, "sending the review of #%u\xe2\x80\xa6", h->number);
    job_start(j);
}

static void note_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    struct Hosting *h = app->hosting;
    text = str_trim(text);
    if (!h || !reviewing(app) || !text.len || !ready(app)) return;
    if (text.len > HOST_MAX_TEXT) {
        app_set_status(app, "the comment is too long for the service");
        return;
    }
    HostJob *j = job_new(app, JOB_NOTE);
    j->number = h->number;
    j->sha = str_dup(j->arena, str_from_cstr(h->head_sha));
    j->body = str_dup(j->arena, text);
    app_set_status(app, "sending the comment on #%u\xe2\x80\xa6", h->number);
    job_start(j);
}

static void event_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    if (!h || item->ref < 1 || item->ref > 3) return;
    static const u8 k_events[] = {0, HOST_REVIEW_COMMENT, HOST_REVIEW_APPROVE,
                                  HOST_REVIEW_REQUEST_CHANGES};
    h->event = k_events[item->ref];
    picker_open(app, PICK_INPUT, "A summary of the review, or Enter for none", summary_answer);
    if (h->summary && app->win->picker.query)
        editor_insert(app->win->picker.query, str_from_cstr(h->summary));
}

static void submit(App *app) {
    struct Hosting *h = app->hosting;
    if (!ready(app)) return;
    if (!reviewing(app)) {
        not_reviewing(app);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    ReviewComment *mine;
    u32 n = review_drafts(app, scratch.arena, &mine);
    scratch_end(scratch);
    static const char *const choices[] = {"Cancel", "Comment", "Approve", "Request changes"};
    char title[200];
    // The service takes no verdict from the author of the pull request.
    bool own = h->login[0] && !strcmp(h->login, h->author);
    if (own)
        snprintf(title, sizeof title,
                 "#%u is your own %s: its review, with %u comment%s written here, is sent as",
                 h->number, hosting_service(h->provider)->pull, n, n == 1 ? "" : "s");
    else
        snprintf(title, sizeof title, "Send the review of #%u, with %u comment%s written here, as",
                 h->number, n, n == 1 ? "" : "s");
    app_ask(app, title, choices, own ? 2 : 4, event_answer);
}

// --- answers ------------------------------------------------------------------------------------

// --- signing in ---------------------------------------------------------------------------------
//
// No token: the person signs in with the service's command-line program, in a terminal, and
// asks again. Wye never sees a password and keeps no token.

// The service's own sign-in, for the host the last question found no token for; false for a
// service with no command-line program (Bitbucket), whose token is made on its site.
static bool connect_command(const struct Hosting *h, char *out, usize cap) {
    const HostService *service = hosting_service(h->provider);
    if (!service->cli) return false;
    const char *host = h->connect_host[0] ? h->connect_host : NULL;
    if (h->provider == HOST_GITLAB)
        snprintf(out, cap, "glab auth login --hostname %s", host ? host : "gitlab.com");
    else
        snprintf(out, cap, "gh auth login --hostname %s --scopes repo,read:org",
                 host ? host : "github.com");
    return true;
}

static void connect_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Hosting *h = app->hosting;
    char command[400];
    if (!h || !connect_command(h, command, sizeof command)) return;
    const char *cli = hosting_service(h->provider)->cli;
    switch (item->ref) {
    case 1:
        h->connecting = true;
        app_run_action(app, "hosting-pull-requests");
        break;
    case 2: {
        char title[64];
        snprintf(title, sizeof title, "%s auth login", cli);
        terminal_run(app, title, str_from_cstr(command), app->root, NULL);
        break;
    }
    case 3:
        app_set_status(app, clipboard_set(str_from_cstr(command))
                                ? "command copied: run it in a terminal, then connect"
                                : "the command could not be copied");
        break;
    default:
        break;
    }
}

static void connect_ask(App *app, const HostJob *j) {
    struct Hosting *h = app->hosting;
    copy_str(h->connect_host, sizeof h->connect_host, j->host);
    const HostService *service = hosting_service(h->provider);
    char command[400], title[600];
    if (!connect_command(h, command, sizeof command)) {
        // No program to sign in with: the token is made on the service's site.
        app_set_status(app, "hosting: no token for %s: set %s in the environment Wye starts in",
                       service->name, service->env);
        h->connecting = false;
        return;
    }
    if (h->connecting)
        snprintf(title, sizeof title, "Could not connect: %.*s", (int)MIN(j->error.len, 200),
                 j->error.ptr);
    else
        snprintf(title, sizeof title,
                 "Connect with the %s CLI. Run this in a terminal, then connect: %s", service->name,
                 command);
    h->connecting = false;
    char connect[64], run[64];
    snprintf(connect, sizeof connect, "Connect with %s CLI", service->name);
    snprintf(run, sizeof run, "Run %s auth login in a terminal", service->cli);
    const char *choices[] = {"Cancel", connect, run, "Copy the command"};
    app_ask(app, title, choices, ARRAY_LEN(choices), connect_answer);
}

static void job_done(void *arg) {
    HostJob *j = arg;
    App *app = j->app;
    struct Hosting *h = app->hosting;
    if (h && j->generation == app->hosting_generation) {
        if (h->pending) h->pending--;
        // Known once the remote was read: what the menus and messages name from now on.
        if (j->host.len) h->provider = j->provider;
        if (j->kind == JOB_SET_VIEWED) {
            // Kept as asked even when it failed: it is not asked again and again.
            h->marking = false;
            KnownFile *k = known_file(h, j->path);
            if (k) k->viewed = j->on;
            h->marks_seen = 0;
        }
        if (!j->ok) {
            app_set_status(app, "hosting: %.*s", (int)MIN(j->error.len, 220), j->error.ptr);
            // Asked by the person, and there is no token: how to sign in. A review that only
            // looked for its pull request stays quiet.
            if (j->no_token && j->kind != JOB_FIND) connect_ask(app, j);
        } else {
            h->connecting = false;
            switch (j->kind) {
            case JOB_PULLS:
                pulls_ready(app, j);
                break;
            case JOB_OPEN:
                opened(app, j);
                break;
            case JOB_FIND:
                found(app, j);
                break;
            case JOB_REFRESH:
                if (h->number == j->number) {
                    take_details(app, j);
                    if (!j->note.len)
                        app_set_status(app, "#%u is as the service has it", h->number);
                }
                break;
            case JOB_SUBMIT:
                if (h->number == j->number) {
                    review_drafts_sent(app, j->sent, j->sent_count);
                    static const char *const k_said[] = {
                        [HOST_REVIEW_COMMENT] = "review sent as a comment",
                        [HOST_REVIEW_APPROVE] = "review sent: approved",
                        [HOST_REVIEW_REQUEST_CHANGES] = "review sent: changes requested",
                    };
                    const char *said = k_said[j->review.event];
                    take_details(app, j);
                    app_set_status(app, "#%u: %s", h->number, said);
                }
                break;
            case JOB_NOTE:
                if (h->number == j->number) {
                    take_details(app, j);
                    app_set_status(app, "#%u: comment sent", h->number);
                }
                break;
            case JOB_REPLY:
                app_set_status(app, "reply sent");
                break;
            case JOB_RESOLVE:
                app_set_status(app, j->on ? "thread resolved" : "thread open again");
                break;
            case JOB_CHECKS:
                checks_ready(app, j);
                break;
            case JOB_LOG:
                log_ready(app, j);
                break;
            case JOB_RERUN:
                app_set_status(app, "%.*s runs again", (int)MIN(j->name.len, 160), j->name.ptr);
                break;
            case JOB_SET_VIEWED:
                break;
            }
        }
        app->dirty = true;
    }
    if (j->arena) arena_free(j->arena);
    free(j);
}

// --- every loop ---------------------------------------------------------------------------------

// The first file read here and not viewed there, or the other way round, or NULL.
static KnownFile *next_mark(App *app, bool *on) {
    struct Hosting *h = app->hosting;
    u32 n = review_file_count(app);
    for (u32 i = 0; i < n; i++) {
        bool reviewed = false;
        Str path = review_file_state(app, i, &reviewed);
        KnownFile *k = known_file(h, path);
        if (!k || k->viewed == reviewed) continue; // a file the service does not list is left
        *on = reviewed;
        return k;
    }
    return NULL;
}

void hosting_tick(App *app) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !configured(app) || !reviewing(app)) return;
    if (h->detail_due) apply_details(app);
    u64 serial = review_marks_serial(app);
    if (h->marking || !h->node[0] || serial == h->marks_seen) return;
    bool on = false;
    KnownFile *k = next_mark(app, &on);
    if (!k) {
        h->marks_seen = serial;
        return;
    }
    h->marking = true;
    HostJob *j = job_new(app, JOB_SET_VIEWED);
    j->node = str_dup(j->arena, str_from_cstr(h->node));
    j->path = str_dup(j->arena, str_from_cstr(k->path));
    j->on = on;
    job_start(j);
}

bool hosting_busy(const App *app) {
    const struct Hosting *h = app->hosting;
    if (!h) return false;
    if (h->pending) return true;
    // Marks not yet compared with the service's: the next tick sends what differs.
    App *a = (App *)app;
    return h->number && configured(a) && reviewing(a) && h->node[0] &&
           (h->detail_due || review_marks_serial(a) != h->marks_seen);
}

void hosting_shutdown(App *app) {
    struct Hosting *h = app->hosting;
    app->hosting_generation++;
    if (!h) return;
    if (h->pulls_arena) arena_free(h->pulls_arena);
    if (h->checks_arena) arena_free(h->checks_arena);
    if (h->detail_arena) arena_free(h->detail_arena);
    free(h->body);
    free(h->summary);
    forget_files(h);
    array_free(&h->files);
    array_free(&h->threads);
    free(h);
    app->hosting = NULL;
}

bool hosting_review_bar(App *app, const char *spec, char *pull, usize pull_cap, char *checks,
                        usize checks_cap) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !configured(app) || strcmp(spec, h->spec) != 0) return false;
    snprintf(pull, pull_cap, "#%u", h->number);
    snprintf(checks, checks_cap, "%s", h->checks_text);
    return true;
}

bool hosting_review_pull(App *app, const char *spec, HostingPull *out) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !configured(app) || strcmp(spec, h->spec) != 0) return false;
    *out = (HostingPull){.number = h->number,
                         .title = h->title,
                         .author = h->author,
                         .head = h->head_ref,
                         .base = h->base_ref,
                         .checks = h->checks_text,
                         .draft = h->draft,
                         .linked = h->linked,
                         .mine = h->login[0] && !strcmp(h->login, h->author)};
    return true;
}

bool hosting_review_branch(App *app, const char *spec, char *out, usize cap) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !h->head_ref[0] || strcmp(spec, h->spec) != 0) return false;
    snprintf(out, cap, "%s", h->head_ref);
    return true;
}

bool hosting_set_summary(App *app, const char *spec, Str text) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !configured(app) || strcmp(spec, h->spec) != 0) return false;
    free(h->summary);
    h->summary = strndup(text.ptr, text.len);
    ASSERT(h->summary);
    return true;
}

bool hosting_review_note(App *app, const char *spec, u32 index, Str *author, Str *body, i64 *time) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || strcmp(spec, h->spec) != 0 || index >= h->note_count) return false;
    *author = h->notes[index].author;
    *body = h->notes[index].body;
    *time = h->notes[index].created;
    return true;
}

Str hosting_review_body(App *app, const char *spec) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || !h->body || strcmp(spec, h->spec) != 0) return (Str){0};
    return str_from_cstr(h->body);
}

bool hosting_review_title(App *app, const char *spec, char *out, usize cap) {
    struct Hosting *h = app->hosting;
    if (!h || !h->number || strcmp(spec, h->spec) != 0) return false;
    snprintf(out, cap, "Review: #%u %.100s", h->number, h->title);
    return true;
}

// --- actions and queries ----------------------------------------------------------------------

bool hosting_enabled(App *app, const char *action) {
    if (!strcmp(action, "hosting-open-log-line") || !strcmp(action, "hosting-rerun-check")) {
        Tab *t = app_text_tab(app);
        return t && hosting_is_log(app, t->od);
    }
    if (!app->git.repo) return false;
    if (!strcmp(action, "hosting-submit-review") || !strcmp(action, "hosting-refresh") ||
        !strcmp(action, "hosting-pull-menu") || !strcmp(action, "hosting-comment"))
        return configured(app) && reviewing(app);
    return true;
}

void act_hosting(App *app, int what, int b) {
    UNUSED(b);
    struct Hosting *h = state(app);
    switch (what) {
    case HOSTING_PULLS:
        if (!ready(app)) return;
        app_set_status(app, "asking for the open %ss\xe2\x80\xa6", pull_noun(app));
        job_start(job_new(app, JOB_PULLS));
        break;
    case HOSTING_REFRESH: {
        if (!ready(app)) return;
        if (!reviewing(app)) {
            not_reviewing(app);
            return;
        }
        HostJob *j = job_new(app, JOB_REFRESH);
        j->number = h->number;
        j->sha = str_dup(j->arena, str_from_cstr(h->head_sha));
        job_start(j);
        break;
    }
    case HOSTING_SUBMIT:
        submit(app);
        break;
    case HOSTING_COMMENT: {
        if (!ready(app)) return;
        if (!reviewing(app)) {
            not_reviewing(app);
            return;
        }
        char title[120];
        snprintf(title, sizeof title, "A comment on #%u, for its conversation", h->number);
        picker_open(app, PICK_INPUT, title, note_answer);
        break;
    }
    case HOSTING_CHECKS: {
        if (!ready(app)) return;
        // Of the pull request under review, else of the commit checked out.
        HostJob *j = job_new(app, JOB_CHECKS);
        if (reviewing(app)) j->sha = str_dup(j->arena, str_from_cstr(h->head_sha));
        job_start(j);
        break;
    }
    case HOSTING_RERUN: {
        Tab *t = app_text_tab(app);
        if (!t || !hosting_is_log(app, t->od) || !h->log_job[0]) {
            app_set_status(app, "show the log of a check first (hosting-checks)");
            return;
        }
        if (!hosting_service(h->provider)->rerun) {
            app_set_status(app, "%s cannot run one step again: run the pipeline again there",
                           hosting_service(h->provider)->name);
            return;
        }
        static const char *const choices[] = {"Cancel", "Run again"};
        char title[260];
        snprintf(title, sizeof title, "Run %s again on the service?", h->log_name);
        app_ask(app, title, choices, 2, rerun_answer);
        break;
    }
    case HOSTING_OPEN_LOG_LINE:
        open_log_line(app);
        break;
    case HOSTING_MENU: {
        if (!reviewing(app)) {
            not_reviewing(app);
            return;
        }
        const char *service = hosting_service(h->provider)->name;
        char copy[64], open[64];
        snprintf(copy, sizeof copy, "Copy %s link", service);
        snprintf(open, sizeof open, "Open on %s", service);
        const char *choices[] = {"Cancel", "Refresh", copy, open, "Checks\xe2\x80\xa6"};
        char title[260];
        snprintf(title, sizeof title, "#%u %s", h->number, h->title);
        app_ask(app, title, choices, 5, menu_answer);
        break;
    }
    }
}

bool hosting_query(App *app, Str name, Str arg, Arena *arena, Str *out) {
    UNUSED(arg);
    struct Hosting *h = app->hosting;
    if (str_eq(name, S("hosting.state"))) {
        *out = !configured(app) ? S("off") : h && h->pending ? S("asking") : S("idle");
    } else if (str_eq(name, S("hosting.service"))) {
        // The service of the last answer: "GitHub", "GitLab", "Bitbucket", or empty.
        *out = h && h->pull_count + h->number ? str_from_cstr(hosting_service(h->provider)->name)
                                              : S("");
    } else if (str_eq(name, S("hosting.pull"))) {
        *out = h && h->number ? str_fmt(arena, "#%u %s", h->number, h->title) : S("");
    } else if (str_eq(name, S("hosting.checks"))) {
        *out = h ? str_dup(arena, str_from_cstr(h->checks_text)) : S("");
    } else if (str_eq(name, S("hosting.viewed"))) {
        // The files the service has as viewed, in its order.
        Str s = S("");
        for (usize i = 0; h && i < h->files.len; i++)
            if (h->files.items[i].viewed)
                s = str_fmt(arena, "%.*s%s%s", STR_ARG(s), s.len ? "," : "",
                            h->files.items[i].path);
        *out = s;
    } else if (str_eq(name, S("hosting.outdated"))) {
        *out = str_fmt(arena, "%u", h ? h->outdated : 0);
    } else if (str_eq(name, S("hosting.log"))) {
        *out = h && h->log_doc ? str_dup(arena, str_from_cstr(h->log_name)) : S("");
    } else {
        return false;
    }
    return true;
}
