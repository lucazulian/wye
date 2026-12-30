// GitLab and Bitbucket Cloud beside GitHub: which service a remote is on, their tokens, their
// requests and answers as text, where GitLab puts a comment in a diff, and the exchanges against
// tests/fake_gitlab and tests/fake_bitbucket as real servers.
#include "test.h"

#include "base/array.h"
#include "base/json.h"
#include "net/hosting.h"
#include "net/hosting_wire.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// Not a secret: the fakes accept any token but "expired".
#define TOKEN "fake-token-0123456789"
#define SHA_12 "a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1"
#define SHA_15 "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2"
#define BASE_SHA "e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5e5"
#define SESSION_SHA1 "bf73ece3364e97cd642484fd59178767d1753b28" // of "src/collab/session.c"

static HostClient client_of(HostProvider provider) {
    return (HostClient){.provider = provider,
                        .api_base = S("https://api.example.com"),
                        .token = S(TOKEN),
                        .owner = S("acme"),
                        .repo = S("widgets")};
}

// --- which service --------------------------------------------------------------------

TEST(hosting_services_say_what_they_can_do) {
    CHECK(!strcmp(hosting_service(HOST_GITHUB)->name, "GitHub"));
    CHECK(!strcmp(hosting_service(HOST_GITLAB)->pull, "merge request"));
    CHECK(!strcmp(hosting_service(HOST_BITBUCKET)->pull, "pull request"));
    CHECK(!strcmp(hosting_service(HOST_GITLAB)->cli, "glab"));
    CHECK(hosting_service(HOST_BITBUCKET)->cli == NULL);
    CHECK(!strcmp(hosting_service(HOST_BITBUCKET)->env, "BITBUCKET_TOKEN"));
    CHECK(hosting_service(HOST_GITHUB)->viewed && hosting_service(HOST_GITHUB)->rerun);
    CHECK(!hosting_service(HOST_GITLAB)->viewed && hosting_service(HOST_GITLAB)->rerun);
    CHECK(!hosting_service(HOST_BITBUCKET)->viewed && !hosting_service(HOST_BITBUCKET)->rerun);

    CHECK_EQ(hosting_provider(S("github.com"), HOST_GITLAB), HOST_GITHUB);
    CHECK_EQ(hosting_provider(S("GitLab.com"), HOST_GITHUB), HOST_GITLAB);
    CHECK_EQ(hosting_provider(S("bitbucket.ORG"), HOST_GITHUB), HOST_BITBUCKET);
    CHECK_EQ(hosting_provider(S("git.example.com"), HOST_GITLAB), HOST_GITLAB);
    CHECK_EQ(hosting_provider(S("git.example.com"), HOST_GITHUB), HOST_GITHUB);
    CHECK_EQ(hosting_provider(S("gitlab.com.example.com"), HOST_GITHUB), HOST_GITHUB);
}

TEST(hosting_remote_of_gitlab_may_name_groups) {
    Arena *a = arena_new(0);
    HostRemote r;
    CHECK(hosting_remote_parse(a, S("git@gitlab.com:acme/team/widgets.git"), &r));
    CHECK_STR(r.owner, S("acme/team"));
    CHECK_STR(r.repo, S("widgets"));
    CHECK_EQ(r.provider, HOST_GITLAB);
    CHECK(hosting_remote_parse(a, S("https://git.example.com/a/b/c/d/e"), &r));
    CHECK_STR(r.owner, S("a/b/c/d"));
    CHECK_EQ(r.provider, HOST_GITHUB);
    CHECK(hosting_remote_parse(a, S("git@bitbucket.org:acme/widgets.git"), &r));
    CHECK_EQ(r.provider, HOST_BITBUCKET);
    CHECK_STR(r.owner, S("acme"));
    // GitHub's and Bitbucket's own hosts have no groups.
    CHECK(!hosting_remote_parse(a, S("git@github.com:acme/team/widgets.git"), &r));
    CHECK(!hosting_remote_parse(a, S("https://bitbucket.org/acme/team/widgets"), &r));
    CHECK(!hosting_remote_parse(a, S("https://gitlab.com/acme//widgets"), &r));
    // Up to HOST_MAX_GROUPS parts.
    char url[256] = "https://gitlab.com";
    for (u32 i = 0; i < HOST_MAX_GROUPS; i++) strcat(url, "/g");
    strcat(url, "/repo");
    CHECK(hosting_remote_parse(a, str_from_cstr(url), &r));
    CHECK_EQ(r.owner.len, HOST_MAX_GROUPS * 2 - 1);
    snprintf(url, sizeof url, "https://gitlab.com");
    for (u32 i = 0; i <= HOST_MAX_GROUPS; i++) strcat(url, "/g");
    strcat(url, "/repo");
    CHECK(!hosting_remote_parse(a, str_from_cstr(url), &r));
    // What is written is read back, groups and all.
    CHECK(hosting_remote_parse(a, S("ssh://git@gitlab.com/acme/team/widgets"), &r));
    HostRemote back;
    CHECK(hosting_remote_parse(a, hosting_remote_url(a, &r, HOST_REMOTE_SCP), &back));
    CHECK_STR(back.owner, S("acme/team"));
    arena_free(a);
}

TEST(hosting_compare_url_of_each_service) {
    Arena *a = arena_new(0);
    HostRemote r;
    CHECK(hosting_remote_parse(a, S("git@gitlab.com:acme/team/widgets.git"), &r));
    CHECK_STR(hosting_compare_url(a, &r, S("main"), S("wye/fix a")),
              S("https://gitlab.com/acme/team/widgets/-/merge_requests/new?merge_request%5B"
                "target_branch%5D=main&merge_request%5Bsource_branch%5D=wye/fix%20a"));
    CHECK(hosting_remote_parse(a, S("git@bitbucket.org:acme/widgets.git"), &r));
    CHECK_STR(hosting_compare_url(a, &r, S("main"), S("wye/fix&b")),
              S("https://bitbucket.org/acme/widgets/pull-requests/new?dest=main&source="
                "wye/fix%26b"));
    arena_free(a);
}

// --- tokens ---------------------------------------------------------------------------

typedef struct Vars {
    const char *names[3], *values[3];
    u32 asked;
} Vars;

static const char *vars_get(void *user, const char *name) {
    Vars *v = user;
    v->asked++;
    for (u32 i = 0; i < 3 && v->names[i]; i++)
        if (!strcmp(name, v->names[i])) return v->values[i];
    return NULL;
}

TEST(hosting_token_of_each_service_comes_from_its_variable) {
    Arena *a = arena_new(0);
    Str token, error = S("");
    Vars all = {{"GH_TOKEN", "GITLAB_TOKEN", "BITBUCKET_TOKEN"}, {"gh-1", "gl-2", "bb-3"}, 0};
    HostTokenSource src = {.provider = HOST_GITLAB, .env = vars_get, .user = &all};
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("gl-2"));
    src.provider = HOST_BITBUCKET;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("bb-3"));
    src.provider = HOST_GITHUB;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("gh-1"));

    // GitHub's variables are not another service's.
    Vars github = {{"GH_TOKEN", "GITHUB_TOKEN"}, {"gh-1", "gh-2"}, 0};
    src.user = &github;
    src.provider = HOST_GITLAB;
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, 0);
    CHECK_STR(error, S("no token: set GITLAB_TOKEN in the environment"));
    src.provider = HOST_BITBUCKET;
    src.use_cli = true; // Bitbucket has no program to ask
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_STR(error, S("no token: set BITBUCKET_TOKEN in the environment"));

    Vars odd = {{"BITBUCKET_TOKEN"}, {"two words"}, 0};
    src.user = &odd;
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_STR(error, S("BITBUCKET_TOKEN does not hold a token"));
    arena_free(a);
}

static bool write_program(char *path, const char *script) {
    snprintf(path, 64, "/tmp/wye-glab-XXXXXX");
    if (!test_temp_file(path)) return false;
    return os_write_file(path, str_from_cstr(script)) && chmod(path, 0700) == 0;
}

TEST(hosting_token_of_gitlab_is_read_from_what_glab_tells) {
    Arena *a = arena_new(0);
    char path[64];
    Str token, error = S("");
    Vars none = {{NULL}, {NULL}, 0};
    HostTokenSource src = {
        .provider = HOST_GITLAB, .env = vars_get, .user = &none, .use_cli = true};
    // glab writes what it knows of the sign-in to stderr, the token on a line of it.
    CHECK(write_program(path, "#!/bin/sh\n"
                              "echo \"gitlab.com\" >&2\n"
                              "echo \"  ✓ Logged in to gitlab.com as ada ($1 $2 $3 $#)\" >&2\n"
                              "echo \"  ✓ Token: glpat-abc123\" >&2\n"));
    src.cli = path;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("glpat-abc123"));
    os_remove_file(path);
    // Or to stdout, as newer versions do; another host is named to it.
    CHECK(write_program(path, "#!/bin/sh\necho \"Token: $4=$5\"\n"));
    src.host = S("git.example.com");
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("--hostname=git.example.com"));
    src.host = S("gitlab.com");
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("="));
    os_remove_file(path);
    // No token in what it says, or a failure: none, and nothing it printed in the error.
    CHECK(write_program(path, "#!/bin/sh\necho \"Token: \"; echo printed-secret >&2\n"));
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_STR(error, S("no token: set GITLAB_TOKEN, or sign in with `glab auth login`"));
    os_remove_file(path);
    CHECK(write_program(path, "#!/bin/sh\necho \"Token: printed-secret\"\nexit 1\n"));
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, 0);
    CHECK(str_find(error, S("printed-secret")) == STR_NPOS);
    os_remove_file(path);
    arena_free(a);
}

TEST(hosting_token_goes_only_to_the_api_of_its_service) {
    Str gitlab = S("https://gitlab.example.com/api/v4");
    CHECK(hosting_token_allowed(S("https://gitlab.example.com/api/v4/user"), gitlab));
    CHECK(hosting_token_allowed(S("https://GITLAB.example.com/x"), gitlab));
    CHECK(!hosting_token_allowed(S("https://gitlab.example.com:8443/api/v4/user"), gitlab));
    CHECK(!hosting_token_allowed(S("http://gitlab.example.com/api/v4/user"), gitlab));
    CHECK(!hosting_token_allowed(S("https://storage.example.com/trace"), gitlab));
    Str bitbucket = S("https://api.bitbucket.org/2.0");
    CHECK(hosting_token_allowed(S("https://api.bitbucket.org/2.0/user"), bitbucket));
    CHECK(!hosting_token_allowed(S("https://bbuseruploads.s3.amazonaws.com/log"), bitbucket));
    CHECK(!hosting_token_allowed(S("https://bitbucket.org/acme"), bitbucket));
}

// --- GitLab: requests and answers ------------------------------------------------------

TEST(hosting_gitlab_requests_name_the_project_by_its_escaped_path) {
    Arena *a = arena_new(0);
    HostClient c = client_of(HOST_GITLAB);
    c.owner = S("acme/team");
    HostRequest r;
    CHECK(gitlab_req_user(a, &c, &r));
    CHECK_STR(r.url, S("https://api.example.com/user"));
    CHECK(gitlab_req_pulls(a, &c, 2, &r));
    CHECK_STR(r.url, S("https://api.example.com/projects/acme%2Fteam%2Fwidgets/merge_requests?"
                       "state=opened&order_by=updated_at&sort=desc&per_page=100&page=2"));
    CHECK(!strcmp(r.method, "GET"));
    CHECK(gitlab_req_pull(a, &c, 15, &r));
    CHECK_STR(r.url, S("https://api.example.com/projects/acme%2Fteam%2Fwidgets/merge_requests/15"));
    CHECK(!gitlab_req_pull(a, &c, 0, &r));
    CHECK(gitlab_req_pipelines(a, &c, S(SHA_15), &r));
    CHECK_STR(r.url,
              S("https://api.example.com/projects/acme%2Fteam%2Fwidgets/pipelines?sha=" SHA_15
                "&order_by=id&sort=desc&per_page=1"));
    CHECK(!gitlab_req_pipelines(a, &c, S("not-a-sha"), &r));
    c.page = 5;
    CHECK(gitlab_req_jobs(a, &c, 3001, 1, &r));
    CHECK(str_ends_with(r.url, S("/pipelines/3001/jobs?per_page=5&page=1")));
    CHECK(!gitlab_req_jobs(a, &c, 0, 1, &r));
    CHECK(gitlab_req_job_log(a, &c, 9106, &r));
    CHECK(str_ends_with(r.url, S("/jobs/9106/trace")));
    CHECK(r.text);
    CHECK(gitlab_req_job_retry(a, &c, 9106, &r));
    CHECK(str_ends_with(r.url, S("/jobs/9106/retry")));
    CHECK(!strcmp(r.method, "POST"));
    CHECK(!gitlab_req_job_log(a, &c, 0, &r));
    CHECK(gitlab_req_discussions(a, &c, 15, 3, &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/discussions?per_page=5&page=3")));
    CHECK(gitlab_req_resolve(a, &c, 15, S("abc123"), true, &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/discussions/abc123?resolved=true")));
    CHECK(!strcmp(r.method, "PUT"));
    CHECK(gitlab_req_resolve(a, &c, 15, S("abc123"), false, &r));
    CHECK(str_ends_with(r.url, S("?resolved=false")));
    // A discussion's id is hexadecimal: nothing else reaches the URL.
    CHECK(!gitlab_req_resolve(a, &c, 15, S("../x"), true, &r));
    CHECK(!gitlab_req_resolve(a, &c, 15, S("ABC"), true, &r));
    CHECK(!gitlab_req_resolve(a, &c, 15, S(""), true, &r));
    char id[66];
    memset(id, 'a', sizeof id);
    CHECK(gitlab_req_resolve(a, &c, 15, (Str){id, 64}, true, &r));
    CHECK(!gitlab_req_resolve(a, &c, 15, (Str){id, 65}, true, &r));
    CHECK(gitlab_req_reply(a, &c, 15, S("abc"), S("Yes \"so\""), &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/discussions/abc/notes")));
    CHECK_STR(r.body, S("{\"body\":\"Yes \\\"so\\\"\"}"));
    CHECK(!gitlab_req_reply(a, &c, 15, S("abc"), S(""), &r));
    CHECK(gitlab_req_note(a, &c, 15, S("Hi"), &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/notes")));
    CHECK_STR(r.body, S("{\"body\":\"Hi\"}"));
    CHECK(!gitlab_req_note(a, &c, 0, S("Hi"), &r));
    CHECK(gitlab_req_diffs(a, &c, 15, 1, &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/diffs?per_page=5&page=1")));
    CHECK(gitlab_req_draft_delete(a, &c, 15, 7001, &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/draft_notes/7001")));
    CHECK(!strcmp(r.method, "DELETE"));
    CHECK(gitlab_req_publish(a, &c, 15, HOST_REVIEW_COMMENT, &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/draft_notes/bulk_publish")));
    CHECK_EQ(r.body.len, 0);
    CHECK(gitlab_req_publish(a, &c, 15, HOST_REVIEW_REQUEST_CHANGES, &r));
    CHECK_STR(r.body, S("{\"reviewer_state\":\"requested_changes\"}"));
    CHECK(gitlab_req_approve(a, &c, 15, S(SHA_15), &r));
    CHECK(str_ends_with(r.url, S("/merge_requests/15/approve")));
    CHECK_STR(r.body, S("{\"sha\":\"" SHA_15 "\"}"));
    CHECK(!gitlab_req_approve(a, &c, 15, S("nope"), &r));

    // A client that names nothing to ask is refused, and its request left empty.
    c.repo = S("");
    CHECK(!gitlab_req_pull(a, &c, 15, &r));
    CHECK(r.url.len == 0 && r.method == NULL);
    arena_free(a);
}

static const char k_merge_json[] =
    "{\"iid\":15,\"title\":\"Fix it\",\"author\":{\"username\":\"grace\"},"
    "\"source_branch\":\"fix\",\"target_branch\":\"main\",\"sha\":\"" SHA_15 "\","
    "\"web_url\":\"https://gitlab.com/acme/widgets/-/merge_requests/15\","
    "\"description\":\"Body\",\"work_in_progress\":true,\"updated_at\":\"2026-12-10T09:30:00Z\","
    "\"reviewers\":[{\"username\":\"ada\"},{\"name\":\"no login\"}],"
    "\"diff_refs\":{\"base_sha\":\"" BASE_SHA "\",\"start_sha\":\"" BASE_SHA
    "\",\"head_sha\":\"" SHA_15 "\"}}";

TEST(hosting_gitlab_parse_reads_merge_requests) {
    Arena *a = arena_new(0);
    Str error = S("");
    Str login;
    CHECK(gitlab_parse_user(a, S("{\"username\":\"ada\",\"name\":\"Ada\"}"), &login, &error));
    CHECK_STR(login, S("ada"));
    CHECK(!gitlab_parse_user(a, S("{\"name\":\"Ada\"}"), &login, &error));
    CHECK_STR(error, S("the answer names no user"));

    HostPull p;
    GitlabRefs refs;
    CHECK(gitlab_parse_pull(a, str_from_cstr(k_merge_json), &p, &refs, &error));
    CHECK_EQ(p.number, 15);
    CHECK_STR(p.title, S("Fix it"));
    CHECK_STR(p.author, S("grace"));
    CHECK_STR(p.head_ref, S("fix"));
    CHECK_STR(p.base_ref, S("main"));
    CHECK_STR(p.head_sha, S(SHA_15));
    CHECK_STR(p.body, S("Body"));
    CHECK(p.draft);
    CHECK_EQ(p.updated, 1796895000);
    CHECK_EQ(p.reviewer_count, 1);
    CHECK_STR(p.reviewers[0], S("ada"));
    CHECK_STR(p.node_id, S(""));
    CHECK_STR(refs.base_sha, S(BASE_SHA));
    CHECK_STR(refs.start_sha, S(BASE_SHA));
    CHECK_STR(refs.head_sha, S(SHA_15));
    CHECK_EQ(hosting_pull_kind(&p, S("ADA")), HOST_PULL_TO_REVIEW);
    // "draft" wins over the older name.
    CHECK(gitlab_parse_pull(a,
                            S("{\"iid\":1,\"source_branch\":\"b\",\"sha\":\"" SHA_15 "\","
                              "\"draft\":false,\"work_in_progress\":true}"),
                            &p, NULL, &error));
    CHECK(!p.draft);
    CHECK(!gitlab_parse_pull(a, S("{\"iid\":1,\"source_branch\":\"b\"}"), &p, &refs, &error));
    CHECK_STR(error, S("the answer is not a merge request"));
    CHECK_EQ(p.number, 0);
    CHECK_EQ(refs.head_sha.len, 0);
    CHECK(!gitlab_parse_pull(a, S("[]"), &p, NULL, NULL));

    HostPull *list;
    u32 n;
    CHECK(gitlab_parse_pulls(a,
                             S("[{\"iid\":3,\"source_branch\":\"b\",\"sha\":\"" SHA_15 "\"},"
                               "{\"iid\":0},7,{\"iid\":4,\"source_branch\":\"c\",\"sha\":\"" SHA_12
                               "\"}]"),
                             &list, &n, &error));
    CHECK_EQ(n, 2);
    CHECK_EQ(list[1].number, 4);
    CHECK(!gitlab_parse_pulls(a, S("{}"), &list, &n, NULL));
    CHECK_EQ(n, 0);
    arena_free(a);
}

TEST(hosting_gitlab_jobs_are_read_as_checks) {
    Arena *a = arena_new(0);
    Str error = S("");
    u64 id;
    CHECK(gitlab_parse_pipelines(a, S("[{\"id\":3001},{\"id\":2999}]"), &id, &error));
    CHECK_EQ(id, 3001);
    CHECK(gitlab_parse_pipelines(a, S("[]"), &id, &error));
    CHECK_EQ(id, 0);
    CHECK(!gitlab_parse_pipelines(a, S("{}"), &id, &error));

    CHECK_EQ(gitlab_job_state(S("success"), false), HOST_CHECK_PASSED);
    CHECK_EQ(gitlab_job_state(S("success"), true), HOST_CHECK_PASSED);
    CHECK_EQ(gitlab_job_state(S("skipped"), false), HOST_CHECK_SKIPPED);
    CHECK_EQ(gitlab_job_state(S("failed"), false), HOST_CHECK_FAILED);
    CHECK_EQ(gitlab_job_state(S("failed"), true), HOST_CHECK_SKIPPED);
    CHECK_EQ(gitlab_job_state(S("canceled"), false), HOST_CHECK_FAILED);
    CHECK_EQ(gitlab_job_state(S("canceled"), true), HOST_CHECK_SKIPPED);
    CHECK_EQ(gitlab_job_state(S("manual"), false), HOST_CHECK_FAILED);
    CHECK_EQ(gitlab_job_state(S("manual"), true), HOST_CHECK_SKIPPED);
    CHECK_EQ(gitlab_job_state(S("running"), false), HOST_CHECK_PENDING);
    CHECK_EQ(gitlab_job_state(S("created"), true), HOST_CHECK_PENDING);
    CHECK_EQ(gitlab_job_state(S(""), false), HOST_CHECK_PENDING);

    HostCheck *k;
    u32 n;
    CHECK(gitlab_parse_jobs(
        a,
        S("[{\"id\":9106,\"name\":\"test\",\"status\":\"failed\",\"allow_failure\":false,"
          "\"started_at\":\"2026-12-10T10:15:00Z\",\"finished_at\":\"2026-12-10T10:16:11Z\","
          "\"web_url\":\"https://gitlab.com/acme/widgets/-/jobs/9106\"},"
          "{\"id\":9107,\"name\":\"docs\",\"status\":\"manual\",\"allow_failure\":true},"
          "{\"id\":9108,\"name\":\"lint\",\"status\":\"skipped\",\"allow_failure\":true},"
          "{\"id\":9201,\"name\":\"build\",\"status\":\"running\"},"
          "{\"id\":9202,\"name\":\"lint\",\"status\":\"failed\"},"
          "{\"id\":0,\"name\":\"no id\"},{\"id\":5}]"),
        &k, &n, &error));
    CHECK_EQ(n, 5);
    CHECK_EQ(k[0].id, 9106);
    CHECK_STR(k[0].name, S("test"));
    CHECK_STR(k[0].status, S("failed"));
    CHECK_STR(k[0].conclusion, S("failed"));
    CHECK_EQ(k[0].state, HOST_CHECK_FAILED);
    CHECK_EQ(k[0].started, 1796897700);
    CHECK_EQ(k[0].completed, 1796897771);
    CHECK_STR(k[0].url, S("https://gitlab.com/acme/widgets/-/jobs/9106"));
    CHECK_STR(k[0].job, S("9106"));
    CHECK_EQ(k[1].state, HOST_CHECK_SKIPPED);
    CHECK_STR(k[1].conclusion, S("manual, allowed to fail"));
    CHECK_STR(k[2].conclusion, S("skipped"));
    CHECK_EQ(k[3].state, HOST_CHECK_PENDING);
    CHECK_EQ(k[3].conclusion.len, 0);
    // Without "allow_failure" a failure is one.
    CHECK_EQ(k[4].state, HOST_CHECK_FAILED);
    CHECK(!gitlab_parse_jobs(a, S("{\"id\":1}"), &k, &n, NULL));
    arena_free(a);
}

TEST(hosting_gitlab_discussions_become_threads_and_notes) {
    Arena *a = arena_new(0);
    Str error = S("");
    GitlabDiscussion *d;
    u32 n;
    Str json =
        S("[{\"id\":\"d1\",\"notes\":["
          "{\"id\":501,\"body\":\"first\",\"author\":{\"username\":\"ada\"},"
          "\"created_at\":\"2026-12-10T10:00:00Z\",\"resolvable\":true,\"resolved\":true,"
          "\"position\":{\"new_path\":\"a.c\",\"old_path\":\"a.c\",\"head_sha\":\"" SHA_15 "\","
          "\"new_line\":12,\"old_line\":null,"
          "\"line_range\":{\"start\":{\"new_line\":10},\"end\":{\"new_line\":12}}}},"
          "{\"id\":502,\"body\":\"reply\",\"author\":{\"username\":\"grace\"},"
          "\"position\":{\"new_path\":\"other.c\",\"new_line\":99}}]},"
          "{\"id\":\"d2\",\"notes\":[{\"id\":503,\"body\":\"old side\",\"position\":"
          "{\"new_path\":null,\"old_path\":\"gone.c\",\"head_sha\":\"" SHA_15 "\","
          "\"old_line\":40}}]},"
          "{\"id\":\"d3\",\"notes\":[{\"id\":504,\"body\":\"stale\",\"position\":"
          "{\"new_path\":\"a.c\",\"head_sha\":\"" SHA_12 "\",\"new_line\":7,"
          "\"line_range\":{\"start\":{\"new_line\":5}}}}]},"
          "{\"id\":\"d4\",\"individual_note\":true,\"notes\":[{\"id\":801,\"body\":\"on no line\","
          "\"system\":false}]},"
          "{\"id\":\"d5\",\"notes\":[{\"id\":802,\"body\":\"added 1 commit\",\"system\":true}]},"
          "{\"id\":\"d6\",\"notes\":7}]");
    CHECK(gitlab_parse_discussions(a, json, S(SHA_15), &d, &n, &error));
    CHECK_EQ(n, 6);
    CHECK_STR(d[0].id, S("d1"));
    CHECK(d[0].resolvable && d[0].resolved);
    CHECK_EQ(d[0].count, 2);
    HostComment *c = d[0].notes;
    CHECK_EQ(c[0].id, 501);
    CHECK_STR(c[0].path, S("a.c"));
    CHECK_EQ(c[0].line, 12);
    CHECK_EQ(c[0].start_line, 10);
    CHECK_EQ(c[0].side, HOST_SIDE_RIGHT);
    CHECK_STR(c[0].author, S("ada"));
    CHECK_STR(c[0].commit_id, S(SHA_15));
    CHECK_EQ(c[0].created, 1796896800);
    CHECK_EQ(c[0].in_reply_to, 0);
    // A reply is where its discussion is, whatever position it repeats.
    CHECK_EQ(c[1].in_reply_to, 501);
    CHECK_STR(c[1].path, S("a.c"));
    CHECK_EQ(c[1].line, 12);
    CHECK_EQ(c[1].start_line, 10);
    CHECK_STR(d[1].notes[0].path, S("gone.c"));
    CHECK_EQ(d[1].notes[0].side, HOST_SIDE_LEFT);
    CHECK_EQ(d[1].notes[0].line, 40);
    CHECK(!d[1].resolved);
    // Of another head: outdated.
    CHECK_EQ(d[2].notes[0].line, 0);
    CHECK_EQ(d[2].notes[0].start_line, 0);
    CHECK_STR(d[3].notes[0].path, S(""));
    CHECK_EQ(d[4].count, 0);
    CHECK_EQ(d[5].count, 0);
    // Without a head, nothing is outdated.
    CHECK(gitlab_parse_discussions(a, json, S(""), &d, &n, &error));
    CHECK_EQ(d[2].notes[0].line, 7);
    CHECK_EQ(d[2].notes[0].start_line, 5);
    CHECK(!gitlab_parse_discussions(a, S("{}"), S(""), &d, &n, NULL));

    // No more than HOST_MAX_COMMENTS notes, however many discussions hold them.
    ByteBuf many = {0};
    JsonWriter w = json_writer(&many);
    json_begin_array(&w);
    for (u32 i = 0; i < 3; i++) {
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_str(&w, S("d"));
        json_key(&w, "notes");
        json_begin_array(&w);
        for (u32 k = 0; k < HOST_MAX_COMMENTS / 2 + 1; k++) {
            json_begin_object(&w);
            json_key(&w, "id");
            json_write_int(&w, k + 1);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    CHECK(gitlab_parse_discussions(a, (Str){(const char *)many.items, many.len}, S(""), &d, &n,
                                   &error));
    u32 notes = 0;
    for (u32 i = 0; i < n; i++) notes += d[i].count;
    CHECK_EQ(notes, HOST_MAX_COMMENTS);
    array_free(&many);

    HostComment note;
    CHECK(gitlab_parse_note(a, S("{\"id\":901,\"body\":\"ok\",\"author\":{\"username\":\"ada\"}}"),
                            &note, &error));
    CHECK_EQ(note.id, 901);
    CHECK_STR(note.body, S("ok"));
    CHECK(!gitlab_parse_note(a, S("{\"body\":\"ok\"}"), &note, &error));
    CHECK_STR(error, S("the answer is not a comment"));
    arena_free(a);
}

static const char k_session_diff[] =
    "@@ -85,7 +85,7 @@\n     s->state = 17;\n     return net_send(s->net, 17);\n }\n-    int "
    "left = s->state; // never read\n+    int left = s->state; // waits for the peer\n static int "
    "session_step_18(Session *s) {\n     s->state = 18;\n     return net_send(s->net, 18);\n@@ "
    "-117,9 +117,9 @@\n }\n \n static int session_step_24(Session *s) {\n-    s->state = 24;\n-  "
    "  return net_send(s->net, 24);\n-}\n+    s->state = HANDSHAKE + 24;\n+    return "
    "net_send_checked(s->net, 24);\n+    session_handshake_done(s);\n \n static int "
    "session_step_25(Session *s) {\n     s->state = 25;\n";

static bool line_is(const char *diff, HostSide side, u32 line, u32 old_line, u32 new_line,
                    bool added, bool removed) {
    GitlabLine l;
    return gitlab_diff_line(str_from_cstr(diff), side, line, &l) && l.old_line == old_line &&
           l.new_line == new_line && l.added == added && l.removed == removed;
}

TEST(hosting_gitlab_diff_line_finds_both_numbers_of_a_line) {
    const char *d = k_session_diff;
    CHECK(line_is(d, HOST_SIDE_RIGHT, 88, 0, 88, true, false));
    CHECK(line_is(d, HOST_SIDE_LEFT, 88, 88, 0, false, true));
    CHECK(line_is(d, HOST_SIDE_RIGHT, 86, 86, 86, false, false));
    CHECK(line_is(d, HOST_SIDE_LEFT, 89, 89, 89, false, false));
    CHECK(line_is(d, HOST_SIDE_RIGHT, 120, 0, 120, true, false));
    CHECK(line_is(d, HOST_SIDE_RIGHT, 122, 0, 122, true, false));
    CHECK(line_is(d, HOST_SIDE_LEFT, 121, 121, 0, false, true));
    CHECK(line_is(d, HOST_SIDE_RIGHT, 124, 124, 124, false, false));
    // Lines outside the hunks are unchanged ones, before, between and after.
    CHECK(line_is(d, HOST_SIDE_RIGHT, 10, 10, 10, false, false));
    CHECK(line_is(d, HOST_SIDE_LEFT, 100, 100, 100, false, false));
    CHECK(line_is(d, HOST_SIDE_RIGHT, 200, 200, 200, false, false));
    // Where the sides are out of step, the other is counted from the nearest hunk.
    const char *added = "@@ -1,2 +1,3 @@\n a\n+b\n c\n@@ -20,3 +21,1 @@\n-x\n-y\n z\n";
    CHECK(line_is(added, HOST_SIDE_RIGHT, 2, 0, 2, true, false));
    CHECK(line_is(added, HOST_SIDE_LEFT, 2, 2, 3, false, false));
    CHECK(line_is(added, HOST_SIDE_RIGHT, 10, 9, 10, false, false));
    CHECK(line_is(added, HOST_SIDE_LEFT, 19, 19, 20, false, false));
    CHECK(line_is(added, HOST_SIDE_RIGHT, 21, 22, 21, false, false));
    CHECK(line_is(added, HOST_SIDE_LEFT, 20, 20, 0, false, true));
    CHECK(line_is(added, HOST_SIDE_RIGHT, 30, 31, 30, false, false));
    // A side with no lines in a hunk names the line before it.
    const char *inserted = "@@ -3,0 +4,2 @@\n+a\n+b\n";
    CHECK(line_is(inserted, HOST_SIDE_RIGHT, 4, 0, 4, true, false));
    CHECK(line_is(inserted, HOST_SIDE_LEFT, 4, 4, 6, false, false));
    CHECK(line_is(inserted, HOST_SIDE_LEFT, 3, 3, 3, false, false));
    const char *created = "@@ -0,0 +1,2 @@\n+a\n+b\n";
    CHECK(line_is(created, HOST_SIDE_RIGHT, 1, 0, 1, true, false));
    CHECK(line_is(created, HOST_SIDE_RIGHT, 2, 0, 2, true, false));
    const char *deleted = "@@ -1,2 +0,0 @@\n-a\n-b\n";
    CHECK(line_is(deleted, HOST_SIDE_LEFT, 2, 2, 0, false, true));
    // "\ No newline at end of file" and lines before the first hunk count for nothing.
    const char *odd = "diff --git a/x b/x\n+++ b/x\n@@ -1 +1 @@\n-a\n\\ No newline\n+b\n";
    CHECK(line_is(odd, HOST_SIDE_RIGHT, 1, 0, 1, true, false));
    CHECK(line_is(odd, HOST_SIDE_LEFT, 1, 1, 0, false, true));
    GitlabLine l;
    CHECK(!gitlab_diff_line(S("@@ -1 +1 @@\n a\n"), HOST_SIDE_RIGHT, 0, &l));
    CHECK(gitlab_diff_line(S(""), HOST_SIDE_RIGHT, 5, &l));
    CHECK(l.old_line == 5 && l.new_line == 5);
    CHECK(gitlab_diff_line(S("@@ junk\n+a\n"), HOST_SIDE_RIGHT, 1, &l));
    CHECK(!l.added);
}

TEST(hosting_gitlab_line_code_is_sha1_of_the_path) {
    Arena *a = arena_new(0);
    GitlabLine l = {3, 4, false, false};
    CHECK_STR(gitlab_line_code(a, S("abc"), &l), S("a9993e364706816aba3e25717850c26c9cd0d89d_3_4"));
    l = (GitlabLine){0, 88, true, false};
    CHECK_STR(gitlab_line_code(a, S("src/collab/session.c"), &l), S(SESSION_SHA1 "_0_88"));
    CHECK_STR(gitlab_line_code(a, S(""), &l), S("da39a3ee5e6b4b0d3255bfef95601890afd80709_0_88"));
    // The lengths where the padding takes one block or two.
    char text[65];
    memset(text, 'a', sizeof text);
    l = (GitlabLine){1, 0, false, true};
    CHECK_STR(gitlab_line_code(a, (Str){text, 55}, &l),
              S("c1c8bbdc22796e28c0e15163d20899b65621d65a_1_0"));
    CHECK_STR(gitlab_line_code(a, (Str){text, 56}, &l),
              S("c2db330f6083854c99d4b5bfb6e8f29f201be699_1_0"));
    CHECK_STR(gitlab_line_code(a, (Str){text, 64}, &l),
              S("0098ba824b5c16427bd7a1122a5a442a25ec644d_1_0"));
    arena_free(a);
}

TEST(hosting_gitlab_draft_note_holds_its_position) {
    Arena *a = arena_new(0);
    HostClient c = client_of(HOST_GITLAB);
    GitlabRefs refs = {S(BASE_SHA), S(BASE_SHA), S(SHA_15)};
    HostRequest r;
    HostDraftComment d = {
        .path = S("src/collab/session.c"), .body = S("Why?"), .line = 122, .start_line = 120};
    GitlabLine first = {0, 120, true, false}, last = {0, 122, true, false};
    CHECK(gitlab_req_draft(a, &c, 15, &refs, &d, S("src/collab/old.c"), &first, &last, &r));
    CHECK(str_ends_with(r.url, S("/projects/acme%2Fwidgets/merge_requests/15/draft_notes")));
    CHECK(!strcmp(r.method, "POST"));
    CHECK_STR(
        r.body,
        S("{\"note\":\"Why?\",\"position\":{\"position_type\":\"text\",\"base_sha\":\"" BASE_SHA
          "\",\"start_sha\":\"" BASE_SHA "\",\"head_sha\":\"" SHA_15
          "\",\"old_path\":\"src/collab/old.c\",\"new_path\":\"src/collab/session.c\","
          "\"new_line\":122,\"line_range\":{\"start\":{\"line_code\":\"" SESSION_SHA1
          "_0_120\",\"type\":\"new\",\"new_line\":120},\"end\":{\"line_code\":\"" SESSION_SHA1
          "_0_122\",\"type\":\"new\",\"new_line\":122}}}}"));
    // A line both sides have names both; one removed, its old number and type.
    GitlabLine both = {86, 87, false, false};
    d.start_line = 0;
    CHECK(gitlab_req_draft(a, &c, 15, &refs, &d, S(""), NULL, &both, &r));
    CHECK(str_find(r.body, S("\"old_path\":\"src/collab/session.c\",\"new_path\":\"src/collab/"
                             "session.c\",\"old_line\":86,\"new_line\":87}")) != STR_NPOS);
    CHECK(str_find(r.body, S("line_range")) == STR_NPOS);
    GitlabLine gone = {40, 0, false, true};
    CHECK(gitlab_req_draft(a, &c, 15, &refs, &d, S(""), &gone, &gone, &r));
    CHECK(str_find(r.body,
                   S("\"old_line\":40,\"line_range\":{\"start\":{\"line_code\":\"" SESSION_SHA1
                     "_40_0\",\"type\":\"old\",\"old_line\":40}")) != STR_NPOS);
    // On no line: the note alone.
    HostDraftComment summary = {.body = S("Looks good")};
    CHECK(gitlab_req_draft(a, &c, 15, &refs, &summary, S(""), NULL, NULL, &r));
    CHECK_STR(r.body, S("{\"note\":\"Looks good\"}"));
    // Refused: no body, no line for a comment on lines, refs that are not commits.
    HostDraftComment empty = {.path = S("a.c"), .line = 1};
    CHECK(!gitlab_req_draft(a, &c, 15, &refs, &empty, S(""), NULL, &last, &r));
    CHECK(!gitlab_req_draft(a, &c, 15, &refs, &d, S(""), NULL, NULL, &r));
    GitlabRefs none = {0};
    CHECK(!gitlab_req_draft(a, &c, 15, &none, &d, S(""), NULL, &last, &r));
    CHECK(gitlab_req_draft(a, &c, 15, &none, &summary, S(""), NULL, NULL, &r));
    CHECK(!gitlab_req_draft(a, &c, 0, &refs, &summary, S(""), NULL, NULL, &r));

    u64 id;
    Str error = S("");
    CHECK(gitlab_parse_draft(a, S("{\"id\":7001,\"note\":\"x\"}"), &id, &error));
    CHECK_EQ(id, 7001);
    CHECK(!gitlab_parse_draft(a, S("{\"note\":\"x\"}"), &id, &error));
    CHECK_STR(error, S("the answer is not a draft note"));

    GitlabFileDiff *files;
    u32 n;
    CHECK(gitlab_parse_diffs(a,
                             S("[{\"old_path\":\"a\",\"new_path\":\"b\",\"diff\":\"@@\"},"
                               "{\"diff\":\"no path\"},{\"new_path\":\"c\"}]"),
                             &files, &n, &error));
    CHECK_EQ(n, 2);
    CHECK_STR(files[0].old_path, S("a"));
    CHECK_STR(files[0].new_path, S("b"));
    CHECK_STR(files[0].diff, S("@@"));
    CHECK_STR(files[1].diff, S(""));
    arena_free(a);
}

// --- Bitbucket: requests and answers ----------------------------------------------------

TEST(hosting_bitbucket_requests_name_the_repository) {
    Arena *a = arena_new(0);
    HostClient c = client_of(HOST_BITBUCKET);
    HostRequest r;
    CHECK(bitbucket_req_user(a, &c, &r));
    CHECK_STR(r.url, S("https://api.example.com/user"));
    CHECK(bitbucket_req_pulls(a, &c, 2, &r));
    CHECK_STR(r.url, S("https://api.example.com/repositories/acme/widgets/pullrequests?state=OPEN"
                       "&sort=-updated_on&fields=%2Bvalues.reviewers&pagelen=50&page=2"));
    CHECK(bitbucket_req_pull(a, &c, 15, &r));
    CHECK_STR(r.url, S("https://api.example.com/repositories/acme/widgets/pullrequests/15"));
    CHECK(!bitbucket_req_pull(a, &c, 0, &r));
    CHECK(bitbucket_req_commit(a, &c, S("b2b2b2b2b2b2"), &r));
    CHECK(str_ends_with(r.url, S("/repositories/acme/widgets/commit/b2b2b2b2b2b2")));
    CHECK(!bitbucket_req_commit(a, &c, S("zz"), &r));
    c.page = 7;
    CHECK(bitbucket_req_statuses(a, &c, S(SHA_15), 1, &r));
    CHECK(str_ends_with(r.url, S("/commit/" SHA_15 "/statuses?pagelen=7&page=1")));
    CHECK(bitbucket_req_pipelines(a, &c, S(SHA_15), &r));
    CHECK(str_ends_with(r.url,
                        S("/pipelines?target.commit.hash=" SHA_15 "&sort=-created_on&pagelen=1")));
    CHECK(!bitbucket_req_pipelines(a, &c, S("x"), &r));
    CHECK(bitbucket_req_steps(a, &c, S("{0000-0015}"), 2, &r));
    CHECK(str_ends_with(r.url, S("/pipelines/%7B0000-0015%7D/steps?pagelen=7&page=2")));
    CHECK(!bitbucket_req_steps(a, &c, S("{../x}"), 1, &r));
    CHECK(!bitbucket_req_steps(a, &c, S("0000"), 1, &r));
    // A uuid is braces round hexadecimal digits and dashes, nothing else.
    CHECK(bitbucket_req_steps(a, &c, S("{09afAF-}"), 1, &r));
    CHECK(bitbucket_req_steps(a, &c, S("{a}"), 1, &r));
    CHECK(!bitbucket_req_steps(a, &c, S("{}"), 1, &r));
    char longest[66];
    memset(longest, 'a', sizeof longest);
    longest[0] = '{', longest[63] = '}';
    CHECK(bitbucket_req_steps(a, &c, (Str){longest, 64}, 1, &r));
    longest[63] = 'a', longest[64] = '}';
    CHECK(!bitbucket_req_steps(a, &c, (Str){longest, 65}, 1, &r));
    const char *odd[] = {"{/}", "{:}", "{`}", "{g}", "{@}", "{G}", "a00}", "{00a"};
    for (u32 i = 0; i < ARRAY_LEN(odd); i++)
        CHECK(!bitbucket_req_steps(a, &c, str_from_cstr(odd[i]), 1, &r));
    CHECK(bitbucket_req_step_log(a, &c, S("{0000-0015} {0000-0002}"), &r));
    CHECK(str_ends_with(r.url, S("/pipelines/%7B0000-0015%7D/steps/%7B0000-0002%7D/log")));
    CHECK(r.text);
    CHECK(!bitbucket_req_step_log(a, &c, S("{0000-0015}"), &r));
    CHECK(!bitbucket_req_step_log(a, &c, S("9106"), &r));
    CHECK(bitbucket_req_comments(a, &c, 15, 3, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/comments?pagelen=7&page=3")));
    CHECK(bitbucket_req_comment_delete(a, &c, 15, 901, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/comments/901")));
    CHECK(!strcmp(r.method, "DELETE"));
    CHECK(bitbucket_req_resolve(a, &c, 15, 501, true, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/comments/501/resolve")));
    CHECK(!strcmp(r.method, "POST"));
    CHECK(bitbucket_req_resolve(a, &c, 15, 501, false, &r));
    CHECK(!strcmp(r.method, "DELETE"));
    CHECK(!bitbucket_req_resolve(a, &c, 15, 0, true, &r));
    CHECK(bitbucket_req_verdict(a, &c, 15, HOST_REVIEW_APPROVE, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/approve")));
    CHECK(bitbucket_req_verdict(a, &c, 15, HOST_REVIEW_REQUEST_CHANGES, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/request-changes")));
    CHECK(!bitbucket_req_verdict(a, &c, 15, HOST_REVIEW_COMMENT, &r));

    // Comments: on no line, on a line of either side, in reply.
    CHECK(bitbucket_req_comment(a, &c, 15, S("Hi"), NULL, 0, &r));
    CHECK(str_ends_with(r.url, S("/pullrequests/15/comments")));
    CHECK_STR(r.body, S("{\"content\":{\"raw\":\"Hi\"}}"));
    HostDraftComment d = {.path = S("a.c"), .body = S("x"), .line = 9};
    CHECK(bitbucket_req_comment(a, &c, 15, S("On a line"), &d, 0, &r));
    CHECK_STR(r.body, S("{\"content\":{\"raw\":\"On a line\"},\"inline\":{\"path\":\"a.c\","
                        "\"to\":9}}"));
    d.side = HOST_SIDE_LEFT;
    CHECK(bitbucket_req_comment(a, &c, 15, S("Old"), &d, 0, &r));
    CHECK(str_find(r.body, S("\"from\":9")) != STR_NPOS);
    CHECK(bitbucket_req_comment(a, &c, 15, S("Yes"), NULL, 501, &r));
    CHECK_STR(r.body, S("{\"content\":{\"raw\":\"Yes\"},\"parent\":{\"id\":501}}"));
    CHECK(!bitbucket_req_comment(a, &c, 15, S(""), NULL, 0, &r));
    CHECK(!bitbucket_req_comment(a, &c, 0, S("Hi"), NULL, 0, &r));

    // The workspace is one name: no groups.
    c.owner = S("acme/team");
    CHECK(!bitbucket_req_pull(a, &c, 15, &r));
    arena_free(a);
}

TEST(hosting_bitbucket_parse_reads_pages) {
    Arena *a = arena_new(0);
    Str error = S("");
    Str login;
    CHECK(bitbucket_parse_user(a, S("{\"nickname\":\"ada\",\"display_name\":\"Ada\"}"), &login,
                               &error));
    CHECK_STR(login, S("ada"));
    CHECK(!bitbucket_parse_user(a, S("{\"display_name\":\"Ada\"}"), &login, &error));

    HostPull *p;
    u32 n;
    bool more;
    CHECK(bitbucket_parse_pulls(
        a,
        S("{\"next\":\"https://api.bitbucket.org/2.0/x?page=2\",\"values\":["
          "{\"id\":15,\"title\":\"Fix\",\"author\":{\"nickname\":\"grace\"},"
          "\"source\":{\"branch\":{\"name\":\"fix\"},\"commit\":{\"hash\":\"b2b2b2b2b2b2\"}},"
          "\"destination\":{\"branch\":{\"name\":\"main\"}},\"draft\":true,"
          "\"updated_on\":\"2026-12-10T09:30:00.123456+00:00\","
          "\"links\":{\"html\":{\"href\":\"https://bitbucket.org/acme/widgets/pull-requests/15\"}},"
          "\"reviewers\":[{\"nickname\":\"ada\"}]},"
          "{\"id\":16,\"source\":{\"branch\":{\"name\":\"x\"}}}]}"),
        &p, &n, &more, &error));
    CHECK(more);
    CHECK_EQ(n, 1);
    CHECK_EQ(p[0].number, 15);
    CHECK_STR(p[0].author, S("grace"));
    CHECK_STR(p[0].head_ref, S("fix"));
    CHECK_STR(p[0].head_sha, S("b2b2b2b2b2b2"));
    CHECK_STR(p[0].base_ref, S("main"));
    CHECK(p[0].draft);
    CHECK_EQ(p[0].updated, 1796895000);
    CHECK_STR(p[0].url, S("https://bitbucket.org/acme/widgets/pull-requests/15"));
    CHECK_EQ(hosting_pull_kind(&p[0], S("ada")), HOST_PULL_TO_REVIEW);
    CHECK(bitbucket_parse_pulls(a, S("{\"values\":[]}"), &p, &n, &more, &error));
    CHECK(!more);
    CHECK_EQ(n, 0);
    CHECK(!bitbucket_parse_pulls(a, S("{\"values\":7}"), &p, &n, &more, &error));
    CHECK_STR(error, S("the answer is not a list"));
    CHECK(!bitbucket_parse_pulls(a, S("[]"), &p, &n, &more, NULL));

    HostPull one;
    CHECK(!bitbucket_parse_pull(a, S("{\"id\":15}"), &one, &error));
    CHECK_STR(error, S("the answer is not a pull request"));
    CHECK_EQ(one.number, 0);

    Str hash;
    CHECK(bitbucket_parse_commit(a, S("{\"hash\":\"" SHA_15 "\"}"), &hash, &error));
    CHECK_STR(hash, S(SHA_15));
    CHECK(!bitbucket_parse_commit(a, S("{\"hash\":\"not hex\"}"), &hash, &error));
    CHECK_STR(error, S("the answer is not a commit"));
    CHECK_EQ(hash.len, 0);
    arena_free(a);
}

TEST(hosting_bitbucket_statuses_and_steps_are_checks) {
    Arena *a = arena_new(0);
    Str error = S("");
    HostCheck *k;
    u32 n;
    bool more;
    CHECK(bitbucket_parse_statuses(
        a,
        S("{\"values\":["
          "{\"key\":\"lint\",\"name\":\"lint\",\"state\":\"SUCCESSFUL\","
          "\"url\":\"https://ci.example.com/1\",\"created_on\":\"2026-12-10T10:15:00+00:00\","
          "\"updated_on\":\"2026-12-10T10:16:11+00:00\"},"
          "{\"key\":\"build\",\"state\":\"INPROGRESS\",\"updated_on\":\"2026-12-10T10:16:11Z\"},"
          "{\"name\":\"deploy\",\"state\":\"FAILED\"},{\"name\":\"old\",\"state\":\"STOPPED\"},"
          "{\"name\":\"Pipeline #7\",\"state\":\"FAILED\","
          "\"url\":\"https://bitbucket.org/acme/widgets/pipelines/results/7\"},"
          "{\"name\":\"Pipeline #8\",\"state\":\"FAILED\","
          "\"url\":\"https://bitbucket.org/acme/widgets/addon/pipelines/home#!/results/8\"},"
          "{\"state\":\"FAILED\"}]}"),
        &k, &n, &more, &error));
    CHECK_EQ(n, 4);
    CHECK_STR(k[0].name, S("lint"));
    CHECK_EQ(k[0].state, HOST_CHECK_PASSED);
    CHECK_STR(k[0].status, S("SUCCESSFUL"));
    CHECK_EQ(k[0].started, 1796897700);
    CHECK_EQ(k[0].completed, 1796897771);
    CHECK_STR(k[0].url, S("https://ci.example.com/1"));
    CHECK_EQ(k[0].job.len, 0);
    CHECK_STR(k[1].name, S("build"));
    CHECK_EQ(k[1].state, HOST_CHECK_PENDING);
    CHECK_EQ(k[1].completed, 0);
    CHECK_EQ(k[2].state, HOST_CHECK_FAILED);
    CHECK_EQ(k[3].state, HOST_CHECK_FAILED);

    Str uuid;
    CHECK(bitbucket_parse_pipelines(a, S("{\"values\":[{\"uuid\":\"{0000-0015}\"}]}"), &uuid,
                                    &error));
    CHECK_STR(uuid, S("{0000-0015}"));
    CHECK(bitbucket_parse_pipelines(a, S("{\"values\":[{\"uuid\":\"../x\"}]}"), &uuid, &error));
    CHECK_EQ(uuid.len, 0);
    CHECK(bitbucket_parse_pipelines(a, S("{\"values\":[]}"), &uuid, &error));
    CHECK_EQ(uuid.len, 0);

    CHECK(bitbucket_parse_steps(
        a,
        S("{\"values\":["
          "{\"uuid\":\"{0000-0001}\",\"name\":\"build\",\"state\":{\"name\":\"COMPLETED\","
          "\"result\":{\"name\":\"SUCCESSFUL\"}},\"started_on\":\"2026-12-10T10:15:00.000Z\","
          "\"completed_on\":\"2026-12-10T10:16:11.000Z\"},"
          "{\"uuid\":\"{0000-0002}\",\"name\":\"test\",\"state\":{\"name\":\"COMPLETED\","
          "\"result\":{\"name\":\"FAILED\"}}},"
          "{\"uuid\":\"{0000-0003}\",\"state\":{\"name\":\"COMPLETED\",\"result\":"
          "{\"name\":\"NOT_RUN\"}}},"
          "{\"uuid\":\"{0000-0004}\",\"name\":\"deploy\",\"state\":{\"name\":\"IN_PROGRESS\","
          "\"result\":{\"name\":\"FAILED\"}}},"
          "{\"name\":\"no uuid\"}]}"),
        S("{0000-0015}"), &k, &n, &more, &error));
    CHECK_EQ(n, 4);
    CHECK_STR(k[0].name, S("build"));
    CHECK_EQ(k[0].state, HOST_CHECK_PASSED);
    CHECK_STR(k[0].status, S("COMPLETED"));
    CHECK_STR(k[0].conclusion, S("SUCCESSFUL"));
    CHECK_STR(k[0].job, S("{0000-0015} {0000-0001}"));
    CHECK_EQ(k[0].completed, 1796897771);
    CHECK_EQ(k[1].state, HOST_CHECK_FAILED);
    CHECK_STR(k[2].name, S("step"));
    CHECK_EQ(k[2].state, HOST_CHECK_SKIPPED);
    CHECK_EQ(k[3].state, HOST_CHECK_PENDING);
    CHECK_EQ(k[3].conclusion.len, 0);
    arena_free(a);
}

TEST(hosting_bitbucket_comments_are_read) {
    Arena *a = arena_new(0);
    Str error = S("");
    BitbucketComment *c;
    u32 n;
    bool more;
    CHECK(bitbucket_parse_comments(
        a,
        S("{\"next\":\"x\",\"values\":["
          "{\"id\":501,\"content\":{\"raw\":\"first\"},\"user\":{\"nickname\":\"ada\"},"
          "\"created_on\":\"2026-12-10T10:00:00.123456+00:00\",\"inline\":{\"path\":\"a.c\","
          "\"to\":88,\"from\":null},\"resolution\":{\"type\":\"comment_resolution\"},"
          "\"links\":{\"html\":{\"href\":\"https://bitbucket.org/c/501\"}}},"
          "{\"id\":502,\"content\":{\"raw\":\"reply\"},\"parent\":{\"id\":501}},"
          "{\"id\":504,\"inline\":{\"path\":\"b.c\",\"from\":40}},"
          "{\"id\":506,\"inline\":{\"path\":\"c.c\",\"to\":214,\"outdated\":true}},"
          "{\"id\":507,\"deleted\":true},{\"id\":508,\"pending\":true},"
          "{\"id\":801,\"content\":{\"raw\":\"note\"},\"resolution\":null},{\"content\":{}}]}"),
        &c, &n, &more, &error));
    CHECK(more);
    CHECK_EQ(n, 5);
    CHECK_EQ(c[0].c.id, 501);
    CHECK_STR(c[0].c.body, S("first"));
    CHECK_STR(c[0].c.author, S("ada"));
    CHECK_STR(c[0].c.path, S("a.c"));
    CHECK_EQ(c[0].c.line, 88);
    CHECK_EQ(c[0].c.side, HOST_SIDE_RIGHT);
    CHECK_EQ(c[0].c.created, 1796896800);
    CHECK_STR(c[0].c.url, S("https://bitbucket.org/c/501"));
    CHECK(c[0].resolved);
    CHECK_EQ(c[1].c.in_reply_to, 501);
    CHECK_STR(c[1].c.path, S(""));
    CHECK_EQ(c[2].c.side, HOST_SIDE_LEFT);
    CHECK_EQ(c[2].c.line, 40);
    CHECK_STR(c[3].c.path, S("c.c"));
    CHECK_EQ(c[3].c.line, 0);
    CHECK_EQ(c[4].c.id, 801);
    CHECK(!c[4].resolved);

    BitbucketComment one;
    CHECK(bitbucket_parse_comment(a, S("{\"id\":901,\"content\":{\"raw\":\"ok\"}}"), &one, &error));
    CHECK_EQ(one.c.id, 901);
    CHECK(!bitbucket_parse_comment(a, S("{\"id\":902,\"deleted\":true}"), &one, &error));
    CHECK_STR(error, S("the answer is not a comment"));
    arena_free(a);
}

// --- against the scripted services --------------------------------------------------------

typedef struct Fake {
    Process *process;
    Arena *arena;
    HostClient client;
    char log[64];
} Fake;

static Fake fake_start(const char *program, HostProvider provider) {
    Fake f = {.arena = arena_new(MB(1))};
    snprintf(f.log, sizeof f.log, "/tmp/wye-hosting-log-XXXXXX");
    CHECK(test_temp_file(f.log));
    char *argv[] = {(char *)program, "--log", f.log, NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    // Up to a minute: a program built a moment ago may wait for the system to check it.
    for (int i = 0;
         f.process && i < 6000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(10);
    }
    array_push(&out, 0);
    int port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    CHECK(port > 0);
    array_free(&out);
    f.client = (HostClient){.provider = provider,
                            .api_base = str_fmt(f.arena, "http://127.0.0.1:%d", port),
                            .token = S(TOKEN),
                            .owner = S("acme"),
                            .repo = S("widgets"),
                            .timeout_ms = 20000};
    return f;
}

static Str fake_asked(Fake *f) {
    Str log = S("");
    os_read_file(f->arena, f->log, &log);
    return log;
}

static void fake_stop(Fake *f) {
    CHECK(str_find(fake_asked(f), S(TOKEN)) == STR_NPOS);
    process_stop(f->process, 500);
    os_remove_file(f->log);
    arena_free(f->arena);
}

// Whether a line of the log starts with `start`.
static bool asked(Fake *f, const char *start) {
    Str log = fake_asked(f);
    return str_starts_with(log, str_from_cstr(start)) ||
           str_find(log, str_fmt(f->arena, "\n%s", start)) != STR_NPOS;
}

#define GL "/projects/acme%2Fwidgets"
#define BB "/repositories/acme/widgets"

TEST(hosting_gitlab_fetch_merge_requests_and_checks) {
    Fake f = fake_start(WYE_FAKE_GITLAB, HOST_GITLAB);
    Arena *a = f.arena;
    Str login, error = S("");
    CHECK(hosting_fetch_user(a, &f.client, &login, &error));
    CHECK_STR(login, S("ada"));
    CHECK(asked(&f, "GET /user auth=yes"));

    HostPull *pulls;
    u32 count;
    f.client.page = 2;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(pulls[0].number, 15);
    CHECK_EQ(pulls[2].number, 17);
    CHECK(pulls[2].draft);
    CHECK_EQ(hosting_pull_kind(&pulls[0], login), HOST_PULL_TO_REVIEW);
    CHECK_EQ(hosting_pull_kind(&pulls[1], login), HOST_PULL_MINE);
    CHECK(asked(&f, "GET " GL "/merge_requests?state=opened&order_by=updated_at&sort=desc"
                    "&per_page=2&page=2 "));
    f.client.page = 0;

    HostPull pull;
    CHECK(hosting_fetch_pull(a, &f.client, 15, &pull, &error));
    CHECK_STR(pull.head_sha, S(SHA_15));
    CHECK(str_starts_with(pull.body, S("The guest sent its hello")));
    CHECK_STR(pull.url, S("https://example.com/acme/widgets/-/merge_requests/15"));
    CHECK(!hosting_fetch_pull(a, &f.client, 99, &pull, &error));
    CHECK(str_starts_with(error, S("404")));

    // The project of a subgroup is named by its escaped path.
    HostClient team = f.client;
    team.owner = S("acme/team");
    CHECK(hosting_fetch_pull(a, &team, 12, &pull, &error));
    CHECK(asked(&f, "GET /projects/acme%2Fteam%2Fwidgets/merge_requests/12 "));

    HostCheck *checks;
    f.client.page = 3;
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA_15), &checks, &count, &error));
    CHECK_EQ(count, 7);
    CHECK_EQ(checks[5].id, 9106);
    CHECK_EQ(checks[5].state, HOST_CHECK_FAILED);
    CHECK_STR(checks[5].job, S("9106"));
    CHECK_EQ(checks[6].state, HOST_CHECK_SKIPPED);
    HostCheckSummary s = hosting_check_summary(checks, count);
    CHECK_STR(hosting_check_summary_text(a, s), S("5 passed, 1 failed, 1 skipped"));
    CHECK(asked(&f, "GET " GL "/pipelines?sha=" SHA_15 "&order_by=id&sort=desc&per_page=1 "));
    CHECK(asked(&f, "GET " GL "/pipelines/3001/jobs?per_page=3&page=3 "));
    f.client.page = 0;
    // A commit without a pipeline has no checks.
    CHECK(hosting_fetch_checks(a, &f.client, S("0123456789abcdef"), &checks, &count, &error));
    CHECK_EQ(count, 0);

    Str log;
    bool truncated = true;
    CHECK(hosting_fetch_job_log(a, &f.client, S("9106"), &log, &truncated, &error));
    CHECK(!truncated);
    CHECK(asked(&f, "GET " GL "/jobs/9106/trace auth=yes"));
    Str clean = hosting_log_clean(a, log);
    CHECK(str_find(clean, S("section_")) == STR_NPOS);
    CHECK(str_find(clean, S("tests/test_collab.c:214: CHECK failed")) != STR_NPOS);
    CHECK(str_starts_with(clean, S("Running with gitlab-runner 17.5.0\n")));
    CHECK(!hosting_fetch_job_log(a, &f.client, S("4242"), &log, NULL, &error));
    CHECK(!hosting_fetch_job_log(a, &f.client, S("{x} {y}"), &log, NULL, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    CHECK(hosting_rerun_job(a, &f.client, S("9106"), &error));
    CHECK(asked(&f, "POST " GL "/jobs/9106/retry auth=yes"));
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA_15), &checks, &count, &error));
    CHECK_EQ(checks[5].state, HOST_CHECK_PENDING);

    // GitLab keeps no viewed marks: refused before anything is asked.
    HostFileView *views;
    Str node;
    CHECK(!hosting_fetch_viewed(a, &f.client, 15, &views, &count, &node, &error));
    CHECK_STR(error, S("GitLab keeps no viewed marks"));
    CHECK(!hosting_set_viewed(a, &f.client, S("x"), S("a.c"), true, &error));
    CHECK_STR(error, S("GitLab keeps no viewed marks"));
    CHECK(!asked(&f, "GET " GL "/merge_requests/15/diffs"));
    fake_stop(&f);
}

TEST(hosting_gitlab_threads_notes_and_replies) {
    Fake f = fake_start(WYE_FAKE_GITLAB, HOST_GITLAB);
    Arena *a = f.arena;
    Str error = S("");
    HostThread *t;
    u32 count;
    f.client.page = 4;
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 4);
    CHECK_EQ(t[0].comments[0]->id, 501);
    CHECK_EQ(t[0].count, 2);
    CHECK(t[0].resolved);
    CHECK_STR(t[0].node_id, S("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1"));
    CHECK_EQ(t[1].comments[0]->line, 124);
    CHECK_EQ(t[1].comments[0]->start_line, 120);
    CHECK_EQ(t[1].comments[1]->id, 505);
    CHECK(!t[1].resolved);
    CHECK_EQ(t[2].comments[0]->side, HOST_SIDE_LEFT);
    CHECK_EQ(t[2].comments[0]->line, 40);
    CHECK_STR(t[3].comments[0]->path, S("tests/test_collab.c"));
    CHECK_EQ(t[3].comments[0]->line, 0); // made on an older head
    CHECK(asked(&f, "GET " GL "/merge_requests/15/discussions?per_page=4&page=2 "));
    f.client.page = 0;

    CHECK(hosting_resolve_thread(a, &f.client, 15, t[1].node_id, true, &error));
    CHECK(asked(&f, "PUT " GL "/merge_requests/15/discussions/"
                    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa2?resolved=true "));
    CHECK(hosting_resolve_thread(a, &f.client, 15, t[0].node_id, false, &error));
    CHECK(!hosting_resolve_thread(a, &f.client, 15, S("ffff"), true, &error));
    CHECK(str_starts_with(error, S("404")));
    HostComment made;
    CHECK(hosting_reply(a, &f.client, 15, 503, t[1].node_id, S("Done."), &made, &error));
    CHECK_STR(made.body, S("Done."));
    CHECK_STR(made.author, S("ada"));
    CHECK(made.id >= 901);
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK(!t[0].resolved);
    CHECK(t[1].resolved);
    CHECK_EQ(t[1].count, 3);
    CHECK_STR(t[1].comments[2]->body, S("Done."));
    CHECK_EQ(t[1].comments[2]->line, 124);

    HostNote *notes;
    CHECK(hosting_fetch_notes(a, &f.client, 15, &notes, &count, &error));
    CHECK_EQ(count, 1);
    CHECK_EQ(notes[0].id, 801);
    CHECK_STR(notes[0].author, S("linus"));
    HostNote note;
    CHECK(hosting_post_note(a, &f.client, 15, S("Shipping it."), &note, &error));
    CHECK_STR(note.body, S("Shipping it."));
    CHECK(asked(&f, "POST " GL "/merge_requests/15/notes auth=yes {\"body\":\"Shipping it.\"}"));
    CHECK(hosting_fetch_notes(a, &f.client, 15, &notes, &count, &error));
    CHECK_EQ(count, 2);
    CHECK_EQ(notes[1].id, note.id);
    fake_stop(&f);
}

TEST(hosting_gitlab_review_is_drafts_published_at_once) {
    Fake f = fake_start(WYE_FAKE_GITLAB, HOST_GITLAB);
    Arena *a = f.arena;
    Str error = S("");
    HostDraftComment drafts[] = {
        {.path = S("src/collab/session.c"), .body = S("Say why."), .line = 88},
        {.path = S("src/collab/session.c"),
         .body = S("These three."),
         .line = 122,
         .start_line = 120},
        {.path = S("src/collab/net.c"), .body = S("Gone?"), .line = 40, .side = HOST_SIDE_LEFT},
    };
    HostReview review = {.commit_id = S(SHA_15),
                         .body = S("Nearly."),
                         .event = HOST_REVIEW_REQUEST_CHANGES,
                         .comments = drafts,
                         .comment_count = 3};
    u64 id = 7;
    CHECK(hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK_EQ(id, 0);
    CHECK(asked(&f, "GET " GL "/merge_requests/15/diffs?per_page=100&page=1 "));
    CHECK(asked(&f, "POST " GL "/merge_requests/15/draft_notes/bulk_publish auth=yes "
                    "{\"reviewer_state\":\"requested_changes\"}"));
    CHECK(!asked(&f, "POST " GL "/merge_requests/15/approve"));
    Str log = fake_asked(&f);
    CHECK(str_find(log, S("\"line_code\":\"" SESSION_SHA1 "_0_120\"")) != STR_NPOS);
    CHECK(str_find(log, S("\"old_line\":40")) != STR_NPOS);

    HostThread *t;
    u32 count;
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 7);
    CHECK_STR(t[4].comments[0]->body, S("Say why."));
    CHECK_EQ(t[4].comments[0]->line, 88);
    CHECK_EQ(t[5].comments[0]->start_line, 120);
    CHECK_EQ(t[6].comments[0]->side, HOST_SIDE_LEFT);
    HostNote *notes;
    CHECK(hosting_fetch_notes(a, &f.client, 15, &notes, &count, &error));
    CHECK_STR(notes[count - 1].body, S("Nearly."));

    // An approval alone: no drafts, the approval of that commit.
    HostReview approve = {.commit_id = S(SHA_15), .event = HOST_REVIEW_APPROVE};
    CHECK(hosting_submit_review(a, &f.client, 15, &approve, &id, &error));
    CHECK(asked(&f, "POST " GL "/merge_requests/15/approve auth=yes {\"sha\":\"" SHA_15 "\"}"));
    // One's own merge request cannot be approved; the drafts of a failed review are taken back.
    approve.commit_id = S(SHA_12);
    CHECK(!hosting_submit_review(a, &f.client, 12, &approve, &id, &error));
    CHECK(str_starts_with(error, S("401")));
    HostDraftComment refused[] = {
        {.path = S("src/collab/session.c"), .body = S("Kept?"), .line = 88},
        {.path = S("src/collab/session.c"), .body = S("refuse"), .line = 86},
    };
    review = (HostReview){.commit_id = S(SHA_15),
                          .event = HOST_REVIEW_COMMENT,
                          .comments = refused,
                          .comment_count = 2};
    CHECK(!hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK(str_starts_with(error, S("400")));
    CHECK(asked(&f, "DELETE " GL "/merge_requests/15/draft_notes/"));
    // A line the merge request does not change, a file it does not touch, a moved head.
    HostDraftComment elsewhere = {.path = S("README.md"), .body = S("x"), .line = 1};
    review.comments = &elsewhere;
    review.comment_count = 1;
    CHECK(!hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK_STR(error, S("README.md is not changed in the merge request"));
    review.commit_id = S(SHA_12);
    CHECK(!hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK(str_find(error, S("new commits")) != STR_NPOS);
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 7);
    fake_stop(&f);
}

TEST(hosting_bitbucket_fetch_pull_requests_and_checks) {
    Fake f = fake_start(WYE_FAKE_BITBUCKET, HOST_BITBUCKET);
    Arena *a = f.arena;
    Str login, error = S("");
    CHECK(hosting_fetch_user(a, &f.client, &login, &error));
    CHECK_STR(login, S("ada"));

    HostPull *pulls;
    u32 count;
    f.client.page = 2;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(pulls[0].number, 15);
    CHECK_STR(pulls[0].head_sha, S("b2b2b2b2b2b2"));
    CHECK_EQ(hosting_pull_kind(&pulls[0], login), HOST_PULL_TO_REVIEW);
    CHECK_EQ(hosting_pull_kind(&pulls[1], login), HOST_PULL_MINE);
    CHECK(pulls[2].draft);
    CHECK(asked(&f, "GET " BB "/pullrequests?state=OPEN&sort=-updated_on"
                    "&fields=%2Bvalues.reviewers&pagelen=2&page=2 "));
    CHECK(!asked(&f, "GET " BB "/pullrequests?state=OPEN&sort=-updated_on"
                     "&fields=%2Bvalues.reviewers&pagelen=2&page=3 "));
    f.client.page = 0;

    HostPull pull;
    CHECK(hosting_fetch_pull(a, &f.client, 15, &pull, &error));
    CHECK_STR(pull.url, S("https://bitbucket.org/acme/widgets/pull-requests/15"));
    CHECK(!hosting_fetch_pull(a, &f.client, 99, &pull, &error));
    CHECK_STR(error, S("404: Pull request not found"));

    // A pull request's twelve digits are made whole first; the steps of the pipeline come
    // before the statuses, and Pipelines' own status is left out.
    HostCheck *checks;
    CHECK(hosting_fetch_checks(a, &f.client, S("b2b2b2b2b2b2"), &checks, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_STR(checks[0].name, S("build"));
    CHECK_STR(checks[1].name, S("test"));
    CHECK_EQ(checks[1].state, HOST_CHECK_FAILED);
    CHECK_STR(checks[1].job, S("{0000-0015} {0000-0002}"));
    CHECK_STR(checks[2].name, S("lint"));
    CHECK_EQ(checks[2].job.len, 0);
    CHECK(asked(&f, "GET " BB "/commit/b2b2b2b2b2b2 "));
    CHECK(asked(&f, "GET " BB "/pipelines?target.commit.hash=" SHA_15 "&sort=-created_on"
                    "&pagelen=1 "));
    // A commit without a pipeline has its statuses alone.
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA_12), &checks, &count, &error));
    CHECK_EQ(count, 0);

    Str log;
    CHECK(hosting_fetch_job_log(a, &f.client, S("{0000-0015} {0000-0002}"), &log, NULL, &error));
    CHECK(str_find(log, S("tests/test_collab.c:214")) != STR_NPOS);
    CHECK(asked(&f, "GET " BB "/pipelines/%7B0000-0015%7D/steps/%7B0000-0002%7D/log auth=yes"));
    CHECK(asked(&f, "GET /blob/test auth=no"));

    // No step runs again on its own, and no file is marked as viewed.
    CHECK(!hosting_rerun_job(a, &f.client, S("{0000-0015} {0000-0002}"), &error));
    CHECK_STR(error, S("Bitbucket cannot run one job again"));
    HostFileView *views;
    Str node;
    CHECK(!hosting_fetch_viewed(a, &f.client, 15, &views, &count, &node, &error));
    CHECK_STR(error, S("Bitbucket keeps no viewed marks"));
    fake_stop(&f);
}

TEST(hosting_bitbucket_threads_notes_and_review) {
    Fake f = fake_start(WYE_FAKE_BITBUCKET, HOST_BITBUCKET);
    Arena *a = f.arena;
    Str error = S("");
    HostThread *t;
    u32 count;
    f.client.page = 3;
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 4);
    CHECK_EQ(t[0].comments[0]->id, 501);
    CHECK(t[0].resolved);
    CHECK_STR(t[0].node_id, S("501"));
    CHECK_EQ(t[1].comments[0]->id, 503);
    CHECK_EQ(t[1].count, 2);
    // A reply that does not repeat its line is where the comment it answers is.
    CHECK_EQ(t[1].comments[1]->line, 124);
    CHECK_EQ(t[2].comments[0]->side, HOST_SIDE_LEFT);
    CHECK_EQ(t[3].comments[0]->line, 0);
    CHECK(asked(&f, "GET " BB "/pullrequests/15/comments?pagelen=3&page=3 "));
    f.client.page = 0;

    CHECK(hosting_resolve_thread(a, &f.client, 15, S("503"), true, &error));
    CHECK(asked(&f, "POST " BB "/pullrequests/15/comments/503/resolve "));
    CHECK(hosting_resolve_thread(a, &f.client, 15, S("501"), false, &error));
    CHECK(asked(&f, "DELETE " BB "/pullrequests/15/comments/501/resolve "));
    CHECK(!hosting_resolve_thread(a, &f.client, 15, S("503"), true, &error));
    CHECK_STR(error, S("409: Comment already resolved"));
    HostComment made;
    CHECK(hosting_reply(a, &f.client, 15, 503, S("503"), S("Done."), &made, &error));
    CHECK_EQ(made.in_reply_to, 503);
    CHECK(!hosting_reply(a, &f.client, 15, 0, S(""), S("Done."), &made, &error));

    HostNote *notes;
    CHECK(hosting_fetch_notes(a, &f.client, 15, &notes, &count, &error));
    CHECK_EQ(count, 1);
    CHECK_EQ(notes[0].id, 801);
    HostNote note;
    CHECK(hosting_post_note(a, &f.client, 15, S("Shipping it."), &note, &error));
    CHECK(note.id >= 901);

    HostDraftComment drafts[] = {
        {.path = S("src/collab/session.c"), .body = S("Say why."), .line = 88},
        {.path = S("src/collab/net.c"), .body = S("Gone?"), .line = 40, .side = HOST_SIDE_LEFT},
    };
    HostReview review = {.commit_id = S(SHA_15),
                         .body = S("Nearly."),
                         .event = HOST_REVIEW_APPROVE,
                         .comments = drafts,
                         .comment_count = 2};
    u64 id = 7;
    CHECK(hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK_EQ(id, 0);
    CHECK(asked(&f, "POST " BB "/pullrequests/15/approve "));
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 6);
    CHECK_STR(t[4].comments[0]->body, S("Say why."));
    CHECK_EQ(t[5].comments[0]->side, HOST_SIDE_LEFT);
    review.event = HOST_REVIEW_REQUEST_CHANGES;
    review.comment_count = 0;
    CHECK(hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK(asked(&f, "POST " BB "/pullrequests/15/request-changes "));

    // A comment refused: nothing more is sent, and what was said is deleted again.
    HostDraftComment refused[] = {
        {.path = S("src/collab/session.c"), .body = S("Kept?"), .line = 88},
        {.path = S("src/collab/session.c"), .body = S("refuse"), .line = 86},
    };
    review = (HostReview){.commit_id = S(SHA_15),
                          .body = S("Summary."),
                          .event = HOST_REVIEW_REQUEST_CHANGES,
                          .comments = refused,
                          .comment_count = 2};
    CHECK(!hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK(str_starts_with(error, S("400")));
    CHECK(str_find(fake_asked(&f), S("Summary.")) == STR_NPOS);
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 6); // "Kept?" was deleted again

    // One's own pull request: refused, and what was said for it deleted again.
    review = (HostReview){.commit_id = S(SHA_12),
                          .body = S("Mine."),
                          .event = HOST_REVIEW_APPROVE,
                          .comments = drafts,
                          .comment_count = 1};
    CHECK(!hosting_submit_review(a, &f.client, 12, &review, &id, &error));
    CHECK_STR(error, S("400: You can't approve your own pull request."));
    CHECK(asked(&f, "DELETE " BB "/pullrequests/12/comments/"));
    CHECK(hosting_fetch_notes(a, &f.client, 12, &notes, &count, &error));
    CHECK_EQ(count, 0);
    fake_stop(&f);
}

TEST(hosting_services_failures_are_told_without_the_token) {
    const char *programs[] = {WYE_FAKE_GITLAB, WYE_FAKE_BITBUCKET};
    HostProvider providers[] = {HOST_GITLAB, HOST_BITBUCKET};
    for (u32 i = 0; i < 2; i++) {
        Fake f = fake_start(programs[i], providers[i]);
        Arena *a = f.arena;
        Str login, error = S("");
        f.client.token = S("expired");
        CHECK(!hosting_fetch_user(a, &f.client, &login, &error));
        CHECK(str_starts_with(error, S("401")));
        CHECK_EQ(login.len, 0);
        f.client.token = S("");
        CHECK(!hosting_fetch_user(a, &f.client, &login, &error));
        CHECK(str_starts_with(error, S("401")));
        f.client.token = S(TOKEN);
        // The token goes nowhere but the API it was made for.
        HostClient elsewhere = f.client;
        elsewhere.api_base = S("http://example.com");
        CHECK(!hosting_fetch_user(a, &elsewhere, &login, &error));
        fake_stop(&f);
    }
}
