// The hosting service: the remote's URL, the token, requests and answers as text, references
// in a job's log, and the exchanges against tests/fake_github as a real server.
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
#include <unistd.h>

// Not a secret: the fake accepts any token but "expired".
#define TOKEN "fake-token-0123456789"

static HostClient client(void) {
    return (HostClient){.api_base = S("https://api.example.com"),
                        .token = S(TOKEN),
                        .owner = S("acme"),
                        .repo = S("widgets")};
}

// --- the remote -----------------------------------------------------------------

static bool remote_is(const char *url, const char *host, const char *owner, const char *repo) {
    Arena *a = arena_new(0);
    HostRemote r;
    bool ok = hosting_remote_parse(a, str_from_cstr(url), &r) &&
              str_eq(r.host, str_from_cstr(host)) && str_eq(r.owner, str_from_cstr(owner)) &&
              str_eq(r.repo, str_from_cstr(repo));
    arena_free(a);
    return ok;
}

static bool remote_refused(const char *url) {
    Arena *a = arena_new(0);
    HostRemote r;
    bool refused = !hosting_remote_parse(a, str_from_cstr(url), &r) && !r.host.len &&
                   !r.owner.len && !r.repo.len;
    arena_free(a);
    return refused;
}

TEST(hosting_remote_parse_reads_the_forms_git_writes) {
    CHECK(remote_is("https://github.com/acme/widgets", "github.com", "acme", "widgets"));
    CHECK(remote_is("https://github.com/acme/widgets.git", "github.com", "acme", "widgets"));
    CHECK(remote_is("https://github.com/acme/widgets/", "github.com", "acme", "widgets"));
    CHECK(remote_is("https://github.com/acme/widgets.git/", "github.com", "acme", "widgets"));
    CHECK(remote_is("http://git.example.com/acme/widgets", "git.example.com", "acme", "widgets"));
    CHECK(remote_is("git@github.com:acme/widgets.git", "github.com", "acme", "widgets"));
    CHECK(remote_is("github.com:acme/widgets", "github.com", "acme", "widgets"));
    CHECK(remote_is("ssh://git@github.com/acme/widgets", "github.com", "acme", "widgets"));
    CHECK(remote_is("ssh://git@github.com:22/acme/widgets.git", "github.com", "acme", "widgets"));
    CHECK(remote_is("ssh://github.com/acme/widgets", "github.com", "acme", "widgets"));
    CHECK(remote_is("https://ada@github.com/acme/widgets", "github.com", "acme", "widgets"));
    CHECK(remote_is("https://git.example.com:8443/acme/widgets", "git.example.com", "acme",
                    "widgets"));
    CHECK(remote_is("  https://GitHub.COM/Acme/Widgets.git\n", "github.com", "Acme", "Widgets"));
    CHECK(remote_is("https://github.com/a-b_c/d.e-f_g", "github.com", "a-b_c", "d.e-f_g"));
    // Only one ".git" is the suffix.
    CHECK(
        remote_is("https://github.com/acme/widgets.git.git", "github.com", "acme", "widgets.git"));
    CHECK(remote_is("https://h/o/r", "h", "o", "r"));
    CHECK(remote_is("https://a.b/o/r", "a.b", "o", "r"));
    CHECK(remote_is("git@h:65535/r", "h", "65535", "r"));
    CHECK(remote_is("ssh://h:65535/o/r", "h", "o", "r"));
    CHECK(remote_is("ssh://h:1/o/r", "h", "o", "r"));
}

// The page that opens a pull request: the branches escaped in its path.
TEST(hosting_compare_url_of_a_branch) {
    Arena *arena = arena_new(0);
    HostRemote r;
    CHECK(hosting_remote_parse(arena, S("git@github.com:me/proj.git"), &r));
    CHECK_STR(hosting_compare_url(arena, &r, S("main"), S("wye/fix-ab12")),
              S("https://github.com/me/proj/compare/main...wye/fix-ab12?expand=1"));
    CHECK_STR(hosting_compare_url(arena, &r, S("release#1"), S("a b&c?")),
              S("https://github.com/me/proj/compare/release%231...a%20b%26c%3F?expand=1"));
    // Every byte that is not plain is escaped, the edges of the plain ranges kept.
    CHECK_STR(hosting_compare_url(arena, &r, S("azAZ09-._~/"), S("`{@[:\xc3\xa9")),
              S("https://github.com/me/proj/compare/azAZ09-._~/...%60%7B%40%5B%3A%C3%A9?expand=1"));
    arena_free(arena);
}

TEST(hosting_remote_parse_refuses_anything_odd) {
    CHECK(remote_refused(""));
    CHECK(remote_refused("github.com"));
    CHECK(remote_refused("https://github.com"));
    CHECK(remote_refused("https://github.com/"));
    CHECK(remote_refused("https://github.com/acme"));
    CHECK(remote_refused("https://github.com/acme/"));
    CHECK(remote_refused("https://github.com//widgets"));
    CHECK(remote_refused("https://github.com/acme/widgets/issues"));
    CHECK(remote_refused("https://github.com/acme/widgets//"));
    CHECK(remote_refused("https://github.com/acme/.git"));
    CHECK(remote_refused("https://github.com/acme/.."));
    CHECK(remote_refused("https://github.com/../widgets"));
    CHECK(remote_refused("https://github.com/./widgets"));
    CHECK(remote_refused("https://github.com/acme/widgets?x=1"));
    CHECK(remote_refused("https://github.com/acme/widgets#readme"));
    CHECK(remote_refused("https://github.com/acme/wid gets"));
    CHECK(remote_refused("https://github.com/acme/wid%20gets"));
    CHECK(remote_refused("https://github.com/acme/wid\\gets"));
    CHECK(remote_refused("https://github.com/acme/wid\x7fgets"));
    CHECK(remote_refused("https://github.com/acm\xc3\xa9/widgets"));
    CHECK(remote_refused("https://ada:secret@github.com/acme/widgets"));
    CHECK(remote_refused("https://a@b@github.com/acme/widgets"));
    CHECK(remote_refused("https://@github.com/acme/widgets"));
    CHECK(remote_refused("https:///acme/widgets"));
    CHECK(remote_refused("https://github..com/acme/widgets"));
    CHECK(remote_refused("https://.github.com/acme/widgets"));
    CHECK(remote_refused("https://github.com./acme/widgets"));
    CHECK(remote_refused("https://-github.com/acme/widgets"));
    CHECK(remote_refused("https://github.com-/acme/widgets"));
    CHECK(remote_refused("https://git_hub.com/acme/widgets"));
    CHECK(remote_refused("https://github.com:0/acme/widgets"));
    CHECK(remote_refused("https://github.com:65536/acme/widgets"));
    CHECK(remote_refused("https://github.com:123456/acme/widgets"));
    CHECK(remote_refused("https://github.com:/acme/widgets"));
    CHECK(remote_refused("https://github.com:2a/acme/widgets"));
    CHECK(remote_refused("git://github.com/acme/widgets"));
    CHECK(remote_refused("ftp://github.com/acme/widgets"));
    CHECK(remote_refused("file:///home/ada/widgets"));
    CHECK(remote_refused("/home/ada/widgets.git"));
    CHECK(remote_refused("../widgets"));
    CHECK(remote_refused("git@github.com:/acme/widgets"));
    CHECK(remote_refused("git@github.com:acme"));
    CHECK(remote_refused("git@github.com:22:acme/widgets"));
    CHECK(remote_refused("git@github.com:acme/widgets/extra"));
    CHECK(remote_refused("git@github.com:acme//widgets"));
    CHECK(remote_refused("a b@github.com:acme/widgets"));

    Arena *a = arena_new(0);
    char *big = arena_push(a, 2100, 1);
    memset(big, 'a', 2099);
    big[2099] = 0;
    memcpy(big, "https://h/o/", 12);
    CHECK(remote_refused(big));
    // A name of a hundred characters is the longest.
    Str base = S("https://github.com/acme/");
    char name[102];
    memset(name, 'r', sizeof name);
    HostRemote r;
    CHECK(hosting_remote_parse(a, str_fmt(a, "%.*s%.100s", STR_ARG(base), name), &r));
    CHECK_EQ(r.repo.len, 100);
    CHECK(!hosting_remote_parse(a, str_fmt(a, "%.*s%.101s", STR_ARG(base), name), &r));
    // And a host of 253.
    char host[255];
    memset(host, 'h', sizeof host);
    CHECK(hosting_remote_parse(a, str_fmt(a, "https://%.253s/o/r", host), &r));
    CHECK_EQ(r.host.len, 253);
    CHECK(!hosting_remote_parse(a, str_fmt(a, "https://%.254s/o/r", host), &r));
    arena_free(a);
}

TEST(hosting_remote_url_writes_each_form) {
    Arena *a = arena_new(0);
    HostRemote r = {S("github.com"), S("acme"), S("widgets"), HOST_GITHUB};
    CHECK_STR(hosting_remote_url(a, &r, HOST_REMOTE_HTTPS),
              S("https://github.com/acme/widgets.git"));
    CHECK_STR(hosting_remote_url(a, &r, HOST_REMOTE_SCP), S("git@github.com:acme/widgets.git"));
    CHECK_STR(hosting_remote_url(a, &r, HOST_REMOTE_SSH),
              S("ssh://git@github.com/acme/widgets.git"));
    CHECK_STR(hosting_api_base(a, HOST_GITHUB, S("github.com")), S("https://api.github.com"));
    CHECK_STR(hosting_api_base(a, HOST_GITHUB, S("GitHub.com")), S("https://api.github.com"));
    CHECK_STR(hosting_api_base(a, HOST_GITHUB, S("git.example.com")),
              S("https://git.example.com/api/v3"));
    CHECK_STR(hosting_api_base(a, HOST_GITHUB, S("xgithub.com")), S("https://xgithub.com/api/v3"));
    CHECK_STR(hosting_api_base(a, HOST_GITLAB, S("gitlab.com")), S("https://gitlab.com/api/v4"));
    CHECK_STR(hosting_api_base(a, HOST_GITLAB, S("GitLab.com")), S("https://gitlab.com/api/v4"));
    CHECK_STR(hosting_api_base(a, HOST_GITLAB, S("git.example.com")),
              S("https://git.example.com/api/v4"));
    CHECK_STR(hosting_api_base(a, HOST_BITBUCKET, S("bitbucket.org")),
              S("https://api.bitbucket.org/2.0"));
    // Bitbucket Data Center speaks another API.
    CHECK_STR(hosting_api_base(a, HOST_BITBUCKET, S("git.example.com")), S(""));
    arena_free(a);
}

// --- the token --------------------------------------------------------------------

typedef struct Env {
    const char *gh, *github;
    u32 asked;
} Env;

static const char *env_get(void *user, const char *name) {
    Env *e = user;
    e->asked++;
    if (!strcmp(name, "GH_TOKEN")) return e->gh;
    if (!strcmp(name, "GITHUB_TOKEN")) return e->github;
    return "wrong-variable";
}

TEST(hosting_token_comes_from_the_environment_in_order) {
    Arena *a = arena_new(0);
    Str token, error = S("");
    Env both = {"first-token", "second-token", 0};
    HostTokenSource src = {.env = env_get, .user = &both};
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("first-token"));
    CHECK_EQ(both.asked, 1);

    Env second = {NULL, "  second-token\n", 0};
    src.user = &second;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("second-token"));

    Env blank = {"   ", "second-token", 0};
    src.user = &blank;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("second-token"));

    Env none = {NULL, "", 0};
    src.user = &none;
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, 0);
    CHECK(str_find(error, S("GH_TOKEN")) != STR_NPOS);
    CHECK_EQ(none.asked, 2);

    // What does not look like a token is refused, by the variable's name and not its value.
    Env odd = {"two words", "second-token", 0};
    src.user = &odd;
    error = S("");
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, 0);
    CHECK_STR(error, S("GH_TOKEN does not hold a token"));
    Env odd2 = {NULL, "bell\a", 0};
    src.user = &odd2;
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_STR(error, S("GITHUB_TOKEN does not hold a token"));
    Env high = {"caf\xc3\xa9", NULL, 0};
    src.user = &high;
    CHECK(!hosting_token(a, &src, &token, &error));
    Env del = {"a\x7f", NULL, 0};
    src.user = &del;
    CHECK(!hosting_token(a, &src, &token, &error));

    char longest[HOST_MAX_TOKEN + 2];
    memset(longest, 't', sizeof longest);
    longest[HOST_MAX_TOKEN] = 0;
    Env fits = {longest, NULL, 0};
    src.user = &fits;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, HOST_MAX_TOKEN);
    longest[HOST_MAX_TOKEN] = 't';
    longest[HOST_MAX_TOKEN + 1] = 0;
    CHECK(!hosting_token(a, &src, &token, &error));
    // A NULL error is allowed.
    CHECK(!hosting_token(a, &src, &token, NULL));
    arena_free(a);
}

// A program that answers as `gh auth token` does, or fails.
static bool write_cli(char *path, const char *script) {
    snprintf(path, 64, "/tmp/wye-hosting-cli-XXXXXX");
    if (!test_temp_file(path)) return false;
    return os_write_file(path, str_from_cstr(script)) && chmod(path, 0700) == 0;
}

TEST(hosting_token_asks_the_program_last) {
    Arena *a = arena_new(0);
    char path[64];
    Str token, error = S("");
    Env none = {NULL, NULL, 0};
    CHECK(write_cli(path, "#!/bin/sh\necho \"cli-$1-$2-$#\"\n"));
    HostTokenSource src = {.env = env_get, .user = &none, .use_cli = true, .cli = path};
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("cli-auth-token-2"));
    // The environment still comes first.
    Env set = {"env-token", NULL, 0};
    src.user = &set;
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("env-token"));
    // The public host is the program's default; another one is named to it.
    src.user = &none;
    src.host = S("GitHub.com");
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("cli-auth-token-2"));
    os_remove_file(path);
    CHECK(write_cli(path, "#!/bin/sh\necho \"$3=$4\"\n"));
    src.host = S("git.example.com");
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("--hostname=git.example.com"));
    // A host that is not one is not handed to the program.
    src.host = S("--help");
    CHECK(hosting_token(a, &src, &token, &error));
    CHECK_STR(token, S("="));
    os_remove_file(path);

    // A program that fails, says something odd, or is not there: no token, and nothing of
    // what it printed in the error.
    src.host = S("");
    CHECK(write_cli(path, "#!/bin/sh\necho printed-secret\nexit 1\n"));
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK_EQ(token.len, 0);
    CHECK(str_find(error, S("printed-secret")) == STR_NPOS);
    CHECK(str_find(error, S("gh auth login")) != STR_NPOS);
    os_remove_file(path);
    CHECK(write_cli(path, "#!/bin/sh\necho two words\n"));
    error = S("");
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK(str_find(error, S("words")) == STR_NPOS);
    CHECK(error.len > 0);
    os_remove_file(path);
    error = S("");
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK(error.len > 0);
    // Without the flag the program is not run at all.
    CHECK(write_cli(path, "#!/bin/sh\necho cli-token\n"));
    src.use_cli = false;
    CHECK(!hosting_token(a, &src, &token, &error));
    CHECK(str_find(error, S("GITHUB_TOKEN")) != STR_NPOS);
    os_remove_file(path);
    arena_free(a);
}

TEST(hosting_token_goes_only_to_https_or_this_machine) {
    Str api = S("https://api.github.com");
    CHECK(hosting_token_allowed(S("https://api.github.com/user"), api));
    CHECK(hosting_token_allowed(S("https://API.github.com/user"), api));
    CHECK(hosting_token_allowed(S("https://git.example.com/api/v3"), S("https://git.example.com")));
    CHECK(hosting_token_allowed(S("http://127.0.0.1:8080/user"), S("http://127.0.0.1:8080")));
    CHECK(hosting_token_allowed(S("http://localhost:8080/user"), S("http://localhost:8080/api")));
    CHECK(hosting_token_allowed(S("http://LOCALHOST/user"), S("http://localhost")));
    CHECK(!hosting_token_allowed(S("http://api.github.com/user"), S("http://api.github.com")));
    CHECK(!hosting_token_allowed(S("http://127.0.0.2/user"), S("http://127.0.0.2")));
    CHECK(!hosting_token_allowed(S("http://127.0.0.1.example.com/user"),
                                 S("http://127.0.0.1.example.com")));
    CHECK(!hosting_token_allowed(S("http://localhost.example.com/user"),
                                 S("http://localhost.example.com")));
    CHECK(!hosting_token_allowed(S("ftp://127.0.0.1/user"), S("ftp://127.0.0.1")));
    CHECK(!hosting_token_allowed(S("api.github.com"), api));
    CHECK(!hosting_token_allowed(S(""), api));
    // Only to the API it is for: not another host, port or scheme, nor what a page links to.
    CHECK(!hosting_token_allowed(S("https://github.com/user"), api));
    CHECK(!hosting_token_allowed(S("https://api.github.com.evil.io/user"), api));
    CHECK(!hosting_token_allowed(S("https://api.github.com:8443/user"), api));
    CHECK(!hosting_token_allowed(S("https://gitlab.com/api/v4/user"), api));
    CHECK(!hosting_token_allowed(S("http://127.0.0.1:8081/user"), S("http://127.0.0.1:8080")));
    CHECK(!hosting_token_allowed(S("https://127.0.0.1:8080/user"), S("http://127.0.0.1:8080")));
    CHECK(!hosting_token_allowed(S("https://api.github.com/user"), S("")));
}

// --- times and messages -------------------------------------------------------------

static i64 time_of(const char *text) {
    i64 t = -1;
    return hosting_time_parse(str_from_cstr(text), &t) ? t : -1;
}

TEST(hosting_time_parse_reads_what_the_service_writes) {
    CHECK_EQ(time_of("1970-01-01T00:00:00Z"), 0);
    CHECK_EQ(time_of("1970-01-01T00:00:01Z"), 1);
    CHECK_EQ(time_of("1970-01-02T00:00:00Z"), 86400);
    CHECK_EQ(time_of("2000-02-29T12:00:00Z"), 951825600);
    CHECK_EQ(time_of("2000-03-01T00:00:00Z"), 951868800);
    CHECK_EQ(time_of("2024-02-29T23:59:59Z"), 1709251199);
    CHECK_EQ(time_of("2026-12-10T09:30:00Z"), 1796895000);
    CHECK_EQ(time_of("2026-01-31T10:20:30Z"), 1769854830);
    CHECK_EQ(time_of("2100-03-01T00:00:00Z"), 4107542400);
    CHECK_EQ(time_of("2026-12-10T09:30:00.123Z"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T09:30:00.1234567Z"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T11:30:00+02:00"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T04:00:00-05:30"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T09:30:00.5+00:00"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T23:59:59Z"), 1796947199);
    CHECK_EQ(time_of("2026-12-31T00:00:00Z"), 1798675200);
    CHECK_EQ(time_of("2026-12-10T09:30:00+23:59"), 1796895000 - 86340);

    CHECK_EQ(time_of(""), -1);
    CHECK_EQ(time_of("2026-12-10"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00"), -1);
    CHECK_EQ(time_of("2026-12-10 09:30:00Z"), -1);
    CHECK_EQ(time_of("2026/12/10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12/10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09.30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30.00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00ZZ"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00.Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00.12"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+0200"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+02-00"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+24:00"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+02:60"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+0a:00"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00+02:0a"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00*02:00"), -1);
    CHECK_EQ(time_of("1969-12-31T23:59:59Z"), -1);
    CHECK_EQ(time_of("2026-00-10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-13-10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-00T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-32T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-11-31T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-02-29T09:30:00Z"), -1);
    CHECK_EQ(time_of("2100-02-29T09:30:00Z"), -1);
    CHECK_EQ(time_of("2024-02-30T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T24:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:60:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:60Z"), -1);
    CHECK_EQ(time_of("2o26-12-10T09:30:00Z"), -1);
    CHECK_EQ(time_of("20x6-12-10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-1x-10T09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-1xT09:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T0x:30:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:3x:00Z"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:0xZ"), -1);
    CHECK_EQ(time_of("2026-12-10T09:30:00.1234567890123456789Z"), 1796895000);
    CHECK_EQ(time_of("2026-12-10T09:30:00.12345678901234567890Z"), -1);
    i64 t = 5;
    CHECK(!hosting_time_parse(S("nonsense"), &t));
    CHECK_EQ(t, 0);
}

TEST(hosting_error_message_is_one_bounded_line_without_the_token) {
    Arena *a = arena_new(0);
    Str token = S(TOKEN);
    CHECK_STR(hosting_error_message(a, 404, S("{\"message\":\"Not Found\"}"), token),
              S("404: Not Found"));
    CHECK_STR(hosting_error_message(a, 500, S("<html>oops</html>"), token), S("status 500"));
    CHECK_STR(hosting_error_message(a, 502, S(""), token), S("status 502"));
    CHECK_STR(hosting_error_message(a, 403, S("{\"message\":42}"), token), S("status 403"));
    CHECK_STR(hosting_error_message(a, 403, S("{\"message\":\"  \"}"), token), S("status 403"));
    CHECK_STR(hosting_error_message(a, 422, S("{\"message\":\" a\\nb\\tc\\u007f \"}"), token),
              S("422: a b c "));
    // The token sent back is not repeated, whole or cut by the bound.
    CHECK_STR(hosting_error_message(a, 403, S("{\"message\":\"no: " TOKEN "!\"}"), token),
              S("403: (message withheld)"));
    Str pad =
        S("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
          "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
          "xxxxxxxxxxxxxxxxxxxxxxxxxx");
    CHECK_EQ(pad.len, 198);
    Str cut = hosting_error_message(
        a, 403, str_fmt(a, "{\"message\":\"%.*s%s\"}", STR_ARG(pad), TOKEN), token);
    CHECK_STR(cut, S("403: (message withheld)"));
    // With no token nothing is withheld.
    CHECK_STR(hosting_error_message(a, 403, S("{\"message\":\"no: " TOKEN "\"}"), S("")),
              S("403: no: " TOKEN));
    // A long message is cut between characters.
    Str body = str_fmt(a, "{\"message\":\"%.*s\xc3\xa9\xc3\xa9\xc3\xa9\"}", STR_ARG(pad));
    Str m = hosting_error_message(a, 400, body, token);
    CHECK_STR(m, str_fmt(a, "400: %.*s\xc3\xa9", STR_ARG(pad)));
    // A body too large to be a message is not read.
    char *big = arena_push(a, KB(64) + 32, 1);
    memset(big, ' ', KB(64) + 32);
    memcpy(big, "{\"message\":\"Not Found\"}", 23);
    CHECK_STR(hosting_error_message(a, 404, (Str){big, KB(64)}, token), S("404: Not Found"));
    CHECK_STR(hosting_error_message(a, 404, (Str){big, KB(64) + 1}, token), S("status 404"));
    arena_free(a);
}

// --- requests -----------------------------------------------------------------------

#define BASE "https://api.example.com/repos/acme/widgets/"
#define SHA "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2"

TEST(hosting_requests_name_the_right_addresses) {
    Arena *a = arena_new(0);
    HostClient c = client();
    HostRequest r;
    CHECK(github_req_user(a, &c, &r));
    CHECK_STR(r.url, S("https://api.example.com/user"));
    CHECK(!strcmp(r.method, "GET"));
    CHECK_EQ(r.body.len, 0);
    CHECK(!r.text);

    CHECK(github_req_pulls(a, &c, 1, &r));
    CHECK_STR(r.url, S(BASE "pulls?state=open&sort=updated&direction=desc&per_page=100&page=1"));
    CHECK(!strcmp(r.method, "GET"));
    CHECK(github_req_pulls(a, &c, 3, &r));
    CHECK(str_ends_with(r.url, S("&per_page=100&page=3")));
    CHECK(github_req_pulls(a, &c, 0, &r));
    CHECK(str_ends_with(r.url, S("&page=1")));
    c.page = 7;
    CHECK(github_req_pulls(a, &c, 2, &r));
    CHECK(str_ends_with(r.url, S("&per_page=7&page=2")));
    c.page = 100;
    CHECK(github_req_pulls(a, &c, 2, &r));
    CHECK(str_ends_with(r.url, S("&per_page=100&page=2")));
    c.page = 5000;
    CHECK(github_req_pulls(a, &c, 2, &r));
    CHECK(str_ends_with(r.url, S("&per_page=100&page=2")));
    c.page = 0;

    CHECK(github_req_pull(a, &c, 15, &r));
    CHECK_STR(r.url, S(BASE "pulls/15"));
    CHECK(!github_req_pull(a, &c, 0, &r));
    CHECK_EQ(r.url.len, 0);

    CHECK(github_req_checks(a, &c, S(SHA), 2, &r));
    CHECK_STR(r.url, S(BASE "commits/" SHA "/check-runs?per_page=100&page=2"));
    CHECK(github_req_checks(a, &c, S("ABCDEF0"), 0, &r));
    CHECK_STR(r.url, S(BASE "commits/ABCDEF0/check-runs?per_page=100&page=1"));
    CHECK(github_req_checks(
        a, &c, S("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcdef"), 1, &r));
    CHECK(!github_req_checks(
        a, &c, S("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcdefg"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcde/../f"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcde`0"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcde:0"), 1, &r));
    CHECK(!github_req_checks(a, &c, S("abcde/0"), 1, &r));
    CHECK(!github_req_checks(a, &c, S(""), 1, &r));
    CHECK_EQ(r.url.len, 0);

    CHECK(github_req_job_log(a, &c, 9106, &r));
    CHECK_STR(r.url, S(BASE "actions/jobs/9106/logs"));
    CHECK(r.text);
    CHECK(!strcmp(r.method, "GET"));
    CHECK(github_req_job_log(a, &c, 30000000000ull, &r));
    CHECK_STR(r.url, S(BASE "actions/jobs/30000000000/logs"));
    CHECK(!github_req_job_log(a, &c, 0, &r));
    CHECK(!r.text);
    CHECK(github_req_job_rerun(a, &c, 9106, &r));
    CHECK_STR(r.url, S(BASE "actions/jobs/9106/rerun"));
    CHECK(!strcmp(r.method, "POST"));
    CHECK(!r.text);
    CHECK(!github_req_job_rerun(a, &c, 0, &r));

    CHECK(github_req_comments(a, &c, 15, 2, &r));
    CHECK_STR(r.url, S(BASE "pulls/15/comments?sort=created&direction=asc&per_page=100&page=2"));
    CHECK(github_req_comments(a, &c, 15, 0, &r));
    CHECK(str_ends_with(r.url, S("&page=1")));
    CHECK(!github_req_comments(a, &c, 0, 1, &r));

    CHECK(github_req_reply(a, &c, 15, 503, S("He said \"yes\"\n"), &r));
    CHECK_STR(r.url, S(BASE "pulls/15/comments/503/replies"));
    CHECK(!strcmp(r.method, "POST"));
    CHECK_STR(r.body, S("{\"body\":\"He said \\\"yes\\\"\\n\"}"));
    CHECK(!github_req_reply(a, &c, 0, 503, S("x"), &r));
    CHECK(!github_req_reply(a, &c, 15, 0, S("x"), &r));
    CHECK(!github_req_reply(a, &c, 15, 503, S(""), &r));
    CHECK_EQ(r.url.len, 0);
    char *big = arena_push(a, HOST_MAX_TEXT + 1, 1);
    memset(big, 'x', HOST_MAX_TEXT + 1);
    CHECK(github_req_reply(a, &c, 15, 503, (Str){big, HOST_MAX_TEXT}, &r));
    CHECK(!github_req_reply(a, &c, 15, 503, (Str){big, HOST_MAX_TEXT + 1}, &r));
    arena_free(a);
}

TEST(hosting_requests_refuse_a_client_that_cannot_be_asked) {
    Arena *a = arena_new(0);
    HostRequest r;
    HostClient c = client();
    c.owner = S("ac/me");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    CHECK(!github_req_user(a, &c, &r));
    CHECK(!github_req_thread_states(a, &c, 15, S(""), &r));
    c = client();
    c.repo = S("..");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.repo = S(".");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.repo = S("");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.repo = S("wid?gets");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c = client();
    c.api_base = S("");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.api_base = S("api.example.com");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.api_base = S("https://api.example.com/");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.api_base = S("https://api.example.com/v?x");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    c.api_base = S("https://api.example.com/v#x");
    CHECK(!github_req_pulls(a, &c, 1, &r));
    CHECK_EQ(r.url.len, 0);
    CHECK(r.method == NULL);
    char *big = arena_push(a, HOST_MAX_NAME + 1, 1);
    memset(big, 'a', HOST_MAX_NAME + 1);
    memcpy(big, "https://h/", 10);
    c.api_base = (Str){big, HOST_MAX_NAME};
    CHECK(github_req_pulls(a, &c, 1, &r));
    c.api_base = (Str){big, HOST_MAX_NAME + 1};
    CHECK(!github_req_pulls(a, &c, 1, &r));
    HostReview review = {.commit_id = S(SHA), .body = S("ok")};
    Str error = S("");
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK(error.len > 0);
    arena_free(a);
}

static Str json_at_path(Arena *a, Str json, const char *path) {
    return json_str(json_path(json_parse(a, json, NULL), path), S("(none)"));
}

TEST(hosting_graphql_requests_carry_their_variables) {
    Arena *a = arena_new(0);
    HostClient c = client();
    HostRequest r;
    CHECK(github_req_thread_states(a, &c, 15, S(""), &r));
    CHECK_STR(r.url, S("https://api.example.com/graphql"));
    CHECK(!strcmp(r.method, "POST"));
    CHECK(!r.text);
    const JsonValue *v = json_parse(a, r.body, NULL);
    CHECK(v != NULL);
    CHECK(str_find(json_str(json_get(v, "query"), S("")), S("reviewThreads(first:$first")) !=
          STR_NPOS);
    CHECK(str_find(json_str(json_get(v, "query"), S("")), S("isResolved")) != STR_NPOS);
    CHECK_STR(json_at_path(a, r.body, "variables.owner"), S("acme"));
    CHECK_STR(json_at_path(a, r.body, "variables.repo"), S("widgets"));
    CHECK_EQ(json_int(json_path(v, "variables.number"), 0), 15);
    CHECK_EQ(json_int(json_path(v, "variables.first"), 0), 100);
    CHECK(json_path(v, "variables.after") && json_path(v, "variables.after")->type == JSON_NULL);
    c.page = 2;
    CHECK(github_req_thread_states(a, &c, 15, S("cursor\"1"), &r));
    v = json_parse(a, r.body, NULL);
    CHECK_EQ(json_int(json_path(v, "variables.first"), 0), 2);
    CHECK_STR(json_at_path(a, r.body, "variables.after"), S("cursor\"1"));
    CHECK(!github_req_thread_states(a, &c, 0, S(""), &r));
    CHECK_EQ(r.url.len, 0);
    char *big = arena_push(a, HOST_MAX_NAME + 1, 1);
    memset(big, 'c', HOST_MAX_NAME + 1);
    CHECK(github_req_thread_states(a, &c, 15, (Str){big, HOST_MAX_NAME}, &r));
    CHECK(!github_req_thread_states(a, &c, 15, (Str){big, HOST_MAX_NAME + 1}, &r));

    CHECK(github_req_viewed(a, &c, 15, S(""), &r));
    CHECK(str_find(json_at_path(a, r.body, "query"), S("viewerViewedState")) != STR_NPOS);
    CHECK(str_find(json_at_path(a, r.body, "query"), S("files(first:$first")) != STR_NPOS);
    CHECK(!github_req_viewed(a, &c, 0, S(""), &r));

    CHECK(github_req_thread_resolve(a, &c, S("PRRT_1"), true, &r));
    CHECK_STR(r.url, S("https://api.example.com/graphql"));
    CHECK(str_starts_with(json_at_path(a, r.body, "query"),
                          S("mutation($id:ID!){resolveReviewThread(input:{threadId:$id})")));
    CHECK_STR(json_at_path(a, r.body, "variables.id"), S("PRRT_1"));
    CHECK(github_req_thread_resolve(a, &c, S("PRRT_1"), false, &r));
    CHECK(str_starts_with(json_at_path(a, r.body, "query"),
                          S("mutation($id:ID!){unresolveReviewThread(input:{threadId:$id})")));
    CHECK(!github_req_thread_resolve(a, &c, S(""), true, &r));
    CHECK(github_req_thread_resolve(a, &c, (Str){big, HOST_MAX_NAME}, true, &r));
    CHECK(!github_req_thread_resolve(a, &c, (Str){big, HOST_MAX_NAME + 1}, true, &r));
    CHECK_EQ(r.url.len, 0);

    CHECK(github_req_set_viewed(a, &c, S("PR_1"), S("src/a \"b\".c"), true, &r));
    CHECK(str_find(json_at_path(a, r.body, "query"),
                   S("{markFileAsViewed(input:{pullRequestId:$id,path:$path})")) != STR_NPOS);
    CHECK_STR(json_at_path(a, r.body, "variables.id"), S("PR_1"));
    CHECK_STR(json_at_path(a, r.body, "variables.path"), S("src/a \"b\".c"));
    CHECK(github_req_set_viewed(a, &c, S("PR_1"), S("a.c"), false, &r));
    CHECK(str_find(json_at_path(a, r.body, "query"),
                   S("{unmarkFileAsViewed(input:{pullRequestId:$id,path:$path})")) != STR_NPOS);
    CHECK(!github_req_set_viewed(a, &c, S(""), S("a.c"), true, &r));
    CHECK(!github_req_set_viewed(a, &c, S("PR_1"), S(""), true, &r));
    CHECK(github_req_set_viewed(a, &c, (Str){big, HOST_MAX_NAME}, (Str){big, HOST_MAX_NAME}, true,
                                &r));
    CHECK(!github_req_set_viewed(a, &c, (Str){big, HOST_MAX_NAME + 1}, S("a.c"), true, &r));
    CHECK(!github_req_set_viewed(a, &c, S("PR_1"), (Str){big, HOST_MAX_NAME + 1}, true, &r));
    CHECK_EQ(r.url.len, 0);

    // An installation of one's own keeps GraphQL beside its REST API.
    c.api_base = S("https://git.example.com/api/v3");
    CHECK(github_req_viewed(a, &c, 15, S(""), &r));
    CHECK_STR(r.url, S("https://git.example.com/api/graphql"));
    c.api_base = S("https://git.example.com/xapi/v33");
    CHECK(github_req_viewed(a, &c, 15, S(""), &r));
    CHECK_STR(r.url, S("https://git.example.com/xapi/v33/graphql"));
    arena_free(a);
}

TEST(hosting_review_request_holds_the_comments) {
    Arena *a = arena_new(0);
    HostClient c = client();
    HostRequest r;
    Str error = S("");
    HostDraftComment drafts[] = {
        {.path = S("src/a.c"), .body = S("One \"line\"."), .line = 12},
        {.path = S("src/b.c"),
         .body = S("Several."),
         .line = 30,
         .start_line = 28,
         .side = HOST_SIDE_LEFT},
    };
    HostReview review = {.commit_id = S(SHA),
                         .body = S("Looks good.\n"),
                         .event = HOST_REVIEW_REQUEST_CHANGES,
                         .comments = drafts,
                         .comment_count = 2};
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(r.url, S(BASE "pulls/15/reviews"));
    CHECK(!strcmp(r.method, "POST"));
    CHECK_STR(r.body,
              S("{\"commit_id\":\"" SHA "\",\"event\":\"REQUEST_CHANGES\",\"body\":\"Looks "
                "good.\\n\",\"comments\":[{\"path\":\"src/a.c\",\"line\":12,\"side\":\"RIGHT\","
                "\"body\":\"One \\\"line\\\".\"},{\"path\":\"src/b.c\",\"line\":30,\"side\":"
                "\"LEFT\",\"start_line\":28,\"start_side\":\"LEFT\",\"body\":\"Several.\"}]}"));
    review.event = HOST_REVIEW_APPROVE;
    review.comment_count = 0;
    review.body = S("");
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(r.body,
              S("{\"commit_id\":\"" SHA "\",\"event\":\"APPROVE\",\"body\":\"\",\"comments\":[]}"));
    review.event = HOST_REVIEW_COMMENT;
    review.body = S("x");
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    CHECK(str_find(r.body, S("\"event\":\"COMMENT\"")) != STR_NPOS);
    // Only a comment is enough to say something.
    review.body = S("");
    review.comment_count = 1;
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));

    review.comment_count = 0;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("the review says nothing"));
    CHECK_EQ(r.url.len, 0);
    review.event = HOST_REVIEW_REQUEST_CHANGES;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    review.body = S("x");
    review.event = (HostReviewEvent)3;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("the review is of no kind"));
    review.event = HOST_REVIEW_COMMENT;
    CHECK(!github_req_review(a, &c, 0, &review, &r, &error));
    CHECK_STR(error, S("there is no such pull request"));
    review.commit_id = S("");
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("the review names no commit"));
    review.commit_id = S(SHA);
    // A NULL error is allowed.
    CHECK(!github_req_review(a, &c, 0, &review, &r, NULL));

    char *big = arena_push(a, HOST_MAX_TEXT + 1, 1);
    memset(big, 'x', HOST_MAX_TEXT + 1);
    review.body = (Str){big, HOST_MAX_TEXT};
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    review.body = (Str){big, HOST_MAX_TEXT + 1};
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("the review is too long"));
    review.body = S("x");

    HostDraftComment bad = drafts[0];
    review.comments = &bad;
    review.comment_count = 1;
    bad.path = S("");
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a comment names no file"));
    bad.path = (Str){big, HOST_MAX_NAME + 1};
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    bad.path = (Str){big, HOST_MAX_NAME};
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    bad = drafts[0];
    bad.body = S("");
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a comment is empty"));
    bad.body = (Str){big, HOST_MAX_TEXT + 1};
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a comment is too long"));
    bad.body = (Str){big, HOST_MAX_TEXT};
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    bad = drafts[0];
    bad.line = 0;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a comment is on no line"));
    bad.line = 12;
    bad.start_line = 12;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a comment's lines are the wrong way round"));
    bad.start_line = 13;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    bad.start_line = 11;
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    // The second comment is checked as the first.
    HostDraftComment two[2] = {drafts[0], drafts[0]};
    two[1].line = 0;
    review.comments = two;
    review.comment_count = 2;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));

    HostDraftComment *many = arena_alloc_n(a, HostDraftComment, HOST_MAX_DRAFTS + 1);
    for (u32 i = 0; i <= HOST_MAX_DRAFTS; i++) many[i] = drafts[0];
    review.comments = many;
    review.comment_count = HOST_MAX_DRAFTS;
    CHECK(github_req_review(a, &c, 15, &review, &r, &error));
    review.comment_count = HOST_MAX_DRAFTS + 1;
    CHECK(!github_req_review(a, &c, 15, &review, &r, &error));
    CHECK_STR(error, S("a review holds at most 500 comments"));
    arena_free(a);
}

// --- answers --------------------------------------------------------------------------

static const char k_pull_json[] =
    "{\"number\":15,\"node_id\":\"PR_node15\",\"title\":\"Fix the\\nhandshake\","
    "\"html_url\":\"https://example.com/acme/widgets/pull/15\",\"user\":{\"login\":\"grace\"},"
    "\"draft\":true,\"updated_at\":\"2026-12-10T09:30:00Z\",\"body\":\"Two\\nlines.\","
    "\"head\":{\"ref\":\"fix-handshake\",\"sha\":\"" SHA "\"},\"base\":{\"ref\":\"main\"},"
    "\"requested_reviewers\":[{\"login\":\"Ada\"},{\"id\":3},{\"login\":\"\"},"
    "{\"login\":\"linus\"}]}";

TEST(github_parse_pull_reads_every_field) {
    Arena *a = arena_new(0);
    HostPull p;
    Str error = S("");
    CHECK(github_parse_pull(a, S(k_pull_json), &p, &error));
    CHECK_EQ(error.len, 0);
    CHECK_EQ(p.number, 15);
    CHECK_STR(p.title, S("Fix the handshake"));
    CHECK_STR(p.author, S("grace"));
    CHECK_STR(p.head_ref, S("fix-handshake"));
    CHECK_STR(p.head_sha, S(SHA));
    CHECK_STR(p.base_ref, S("main"));
    CHECK_STR(p.node_id, S("PR_node15"));
    CHECK_STR(p.url, S("https://example.com/acme/widgets/pull/15"));
    CHECK_STR(p.body, S("Two\nlines."));
    CHECK(p.draft);
    CHECK_EQ(p.updated, 1796895000);
    CHECK_EQ(p.reviewer_count, 2);
    CHECK_STR(p.reviewers[0], S("Ada"));
    CHECK_STR(p.reviewers[1], S("linus"));

    CHECK_EQ(hosting_pull_kind(&p, S("ada")), HOST_PULL_TO_REVIEW);
    CHECK_EQ(hosting_pull_kind(&p, S("LINUS")), HOST_PULL_TO_REVIEW);
    CHECK_EQ(hosting_pull_kind(&p, S("Grace")), HOST_PULL_MINE);
    CHECK_EQ(hosting_pull_kind(&p, S("someone")), HOST_PULL_OTHER);
    CHECK_EQ(hosting_pull_kind(&p, S("grac")), HOST_PULL_OTHER);
    CHECK_EQ(hosting_pull_kind(&p, S("gracf")), HOST_PULL_OTHER);
    CHECK_EQ(hosting_pull_kind(&p, S("")), HOST_PULL_OTHER);
    // The author of a pull request who is also asked to review it wrote it.
    p.reviewers[0] = S("grace");
    CHECK_EQ(hosting_pull_kind(&p, S("grace")), HOST_PULL_MINE);
    // No login matches a pull request without an author.
    p.author = S("");
    p.reviewer_count = 0;
    CHECK_EQ(hosting_pull_kind(&p, S("")), HOST_PULL_OTHER);
    arena_free(a);
}

static bool pull_parses(const char *json) {
    Arena *a = arena_new(0);
    HostPull p;
    Str error = S("");
    bool ok = github_parse_pull(a, str_from_cstr(json), &p, &error);
    if (!ok && (p.number || p.head_ref.len || !error.len))
        test_fail(__FILE__, __LINE__, "%s", json);
    arena_free(a);
    return ok;
}

TEST(github_parse_pull_refuses_what_is_not_one) {
    CHECK(pull_parses("{\"number\":1,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(pull_parses("{\"number\":4294967295,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":4294967296,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":0,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":-1,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":1.5,\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":\"1\",\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"head\":{\"ref\":\"b\",\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":1}"));
    CHECK(!pull_parses("{\"number\":1,\"head\":{\"sha\":\"c\"}}"));
    CHECK(!pull_parses("{\"number\":1,\"head\":{\"ref\":\"b\"}}"));
    CHECK(!pull_parses("{\"number\":1,\"head\":\"b\"}"));
    CHECK(!pull_parses("[]"));
    CHECK(!pull_parses("null"));
    CHECK(!pull_parses("{\"number\":1,"));
    CHECK(!pull_parses(""));

    Arena *a = arena_new(0);
    HostPull p;
    // What is missing or of another type is empty, never a failure.
    CHECK(github_parse_pull(a,
                            S("{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},\"title\":3,"
                              "\"user\":\"x\",\"base\":null,\"draft\":\"yes\",\"updated_at\":"
                              "\"soon\",\"body\":null,\"html_url\":\"javascript:alert(1)\","
                              "\"requested_reviewers\":{\"login\":\"ada\"}}"),
                            &p, NULL));
    CHECK_EQ(p.number, 7);
    CHECK_EQ(p.title.len + p.author.len + p.base_ref.len + p.body.len + p.url.len, 0);
    CHECK(!p.draft);
    CHECK_EQ(p.updated, 0);
    CHECK_EQ(p.reviewer_count, 0);
    // A page is an http(s) address in one piece.
    CHECK(github_parse_pull(a,
                            S("{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},"
                              "\"html_url\":\"http://example.com/x\"}"),
                            &p, NULL));
    CHECK_STR(p.url, S("http://example.com/x"));
    CHECK(github_parse_pull(a,
                            S("{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},"
                              "\"html_url\":\"https://example.com/x y\"}"),
                            &p, NULL));
    CHECK_EQ(p.url.len, 0);
    CHECK(github_parse_pull(a,
                            S("{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},"
                              "\"html_url\":\"https://example.com/x\\u007f\"}"),
                            &p, NULL));
    CHECK_EQ(p.url.len, 0);
    CHECK(github_parse_pull(a,
                            S("{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},"
                              "\"html_url\":\"xhttps://example.com/\"}"),
                            &p, NULL));
    CHECK_EQ(p.url.len, 0);
    char *big = arena_push(a, HOST_MAX_NAME + 1, 1);
    memset(big, 'u', HOST_MAX_NAME + 1);
    memcpy(big, "https://h/", 10);
    const char *fmt = "{\"number\":7,\"head\":{\"ref\":\"b\",\"sha\":\"c\"},\"html_url\":\"%.*s\"}";
    CHECK(github_parse_pull(a, str_fmt(a, fmt, HOST_MAX_NAME, big), &p, NULL));
    CHECK_EQ(p.url.len, HOST_MAX_NAME);
    CHECK(github_parse_pull(a, str_fmt(a, fmt, HOST_MAX_NAME + 1, big), &p, NULL));
    CHECK_EQ(p.url.len, 0);
    arena_free(a);
}

TEST(github_parse_bounds_what_it_keeps) {
    Arena *a = arena_new(MB(4));
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    // A title over its bound is cut between two characters; a body likewise.
    char *title = arena_push(a, HOST_MAX_NAME + 8, 1);
    memset(title, 't', HOST_MAX_NAME + 8);
    memcpy(title + HOST_MAX_NAME - 1, "\xc3\xa9", 2);
    char *body = arena_push(a, HOST_MAX_TEXT + 8, 1);
    memset(body, 'b', HOST_MAX_TEXT + 8);
    json_begin_array(&w);
    for (u32 i = 0; i < HOST_MAX_PULLS + 5; i++) {
        json_begin_object(&w);
        json_key(&w, "number");
        json_write_int(&w, i + 1);
        json_key(&w, "title");
        json_write_str(&w, (Str){title, HOST_MAX_NAME + (i ? 8 : 0)});
        json_key(&w, "body");
        json_write_str(&w, (Str){body, i == 0 ? HOST_MAX_TEXT + 8 : i == 1 ? HOST_MAX_TEXT : 1});
        json_key(&w, "head");
        json_begin_object(&w);
        json_key(&w, "ref");
        json_write_str(&w, S("b"));
        json_key(&w, "sha");
        json_write_str(&w, S("c"));
        json_end_object(&w);
        json_key(&w, "requested_reviewers");
        json_begin_array(&w);
        for (u32 k = 0; i < 2 && k < HOST_MAX_REVIEWERS + 3; k++) {
            json_begin_object(&w);
            json_key(&w, "login");
            json_write_str(&w, str_fmt(a, "user%u", k));
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    HostPull *pulls;
    u32 count;
    Str error = S("");
    CHECK(github_parse_pulls(a, (Str){(const char *)b.items, b.len}, &pulls, &count, &error));
    CHECK_EQ(count, HOST_MAX_PULLS);
    CHECK_EQ(pulls[0].title.len, HOST_MAX_NAME - 1);
    CHECK_EQ(pulls[1].title.len, HOST_MAX_NAME - 1);
    CHECK_EQ(pulls[0].body.len, HOST_MAX_TEXT);
    CHECK_EQ(pulls[1].body.len, HOST_MAX_TEXT);
    CHECK_EQ(pulls[0].reviewer_count, HOST_MAX_REVIEWERS);
    CHECK_STR(pulls[0].reviewers[HOST_MAX_REVIEWERS - 1], S("user31"));
    CHECK_EQ(pulls[HOST_MAX_PULLS - 1].number, HOST_MAX_PULLS);
    array_free(&b);

    // An answer over the bound is not read at all.
    char *huge = malloc(HOST_MAX_RESPONSE + 1);
    memset(huge, ' ', HOST_MAX_RESPONSE + 1);
    huge[0] = '[';
    huge[HOST_MAX_RESPONSE - 1] = ']';
    CHECK(github_parse_pulls(a, (Str){huge, HOST_MAX_RESPONSE}, &pulls, &count, &error));
    CHECK_EQ(count, 0);
    huge[HOST_MAX_RESPONSE - 1] = ' ';
    huge[HOST_MAX_RESPONSE] = ']';
    CHECK(!github_parse_pulls(a, (Str){huge, HOST_MAX_RESPONSE + 1}, &pulls, &count, &error));
    CHECK_STR(error, S("the answer is too large"));
    free(huge);
    arena_free(a);
}

TEST(github_parse_pulls_skips_what_is_not_a_pull_request) {
    Arena *a = arena_new(0);
    HostPull *pulls;
    u32 count;
    Str error = S("");
    Str json = str_fmt(
        a, "[%s,{\"number\":3},7,null,{\"number\":9,\"head\":{\"ref\":\"x\",\"sha\":\"y\"}}]",
        k_pull_json);
    CHECK(github_parse_pulls(a, json, &pulls, &count, &error));
    CHECK_EQ(count, 2);
    CHECK_EQ(pulls[0].number, 15);
    CHECK_EQ(pulls[1].number, 9);
    CHECK(github_parse_pulls(a, S("[]"), &pulls, &count, &error));
    CHECK_EQ(count, 0);
    CHECK(pulls != NULL);
    CHECK(!github_parse_pulls(a, S("{\"message\":\"Not Found\"}"), &pulls, &count, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    CHECK(pulls == NULL);
    CHECK_EQ(count, 0);
    CHECK(!github_parse_pulls(a, S("[{\"number\":"), &pulls, &count, NULL));
    arena_free(a);
}

TEST(github_parse_user_reads_the_login) {
    Arena *a = arena_new(0);
    Str login, error = S("");
    CHECK(github_parse_user(a, S("{\"login\":\"ada\",\"id\":1}"), &login, &error));
    CHECK_STR(login, S("ada"));
    CHECK(!github_parse_user(a, S("{\"id\":1}"), &login, &error));
    CHECK_STR(error, S("the answer names no user"));
    CHECK_EQ(login.len, 0);
    CHECK(!github_parse_user(a, S("{\"login\":\"\"}"), &login, &error));
    error = S("");
    CHECK(!github_parse_user(a, S("[\"ada\"]"), &login, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    CHECK(!github_parse_user(a, S("{\"login\":"), &login, NULL));
    arena_free(a);
}

TEST(hosting_checks_are_read_and_counted) {
    Arena *a = arena_new(0);
    Str json =
        S("{\"total_count\":9,\"check_runs\":["
          "{\"id\":9101,\"name\":\"build\",\"status\":\"completed\",\"conclusion\":\"success\","
          "\"started_at\":\"2026-12-10T09:30:00Z\",\"completed_at\":\"2026-12-10T09:30:10Z\","
          "\"html_url\":\"https://example.com/job/9101\",\"app\":{\"slug\":\"github-actions\"}},"
          "{\"id\":30000000001,\"name\":\"test\",\"status\":\"completed\",\"conclusion\":"
          "\"failure\",\"app\":{\"slug\":\"other-ci\"}},"
          "{\"id\":3,\"name\":\"lint\",\"status\":\"in_progress\",\"conclusion\":null,"
          "\"started_at\":\"2026-12-10T09:30:00Z\",\"completed_at\":null},"
          "{\"id\":4,\"name\":\"docs\",\"status\":\"queued\"},"
          "{\"id\":5,\"name\":\"optional\",\"status\":\"completed\",\"conclusion\":\"skipped\"},"
          "{\"id\":6,\"name\":\"slow\",\"status\":\"completed\",\"conclusion\":\"timed_out\"},"
          "{\"name\":\"no id\",\"status\":\"completed\"},{\"id\":8,\"status\":\"completed\"},"
          "{\"id\":0,\"name\":\"zero\"},{\"id\":1.5,\"name\":\"half\"},"
          "{\"id\":9007199254740992,\"name\":\"largest\"},{\"id\":9007199254740994,\"name\":\"x\"},"
          "7]}");
    HostCheck *checks;
    u32 count, total;
    Str error = S("");
    CHECK(github_parse_checks(a, json, &checks, &count, &total, &error));
    CHECK_EQ(count, 7);
    CHECK_EQ(total, 9);
    CHECK_EQ(checks[0].id, 9101);
    CHECK_STR(checks[0].name, S("build"));
    CHECK_STR(checks[0].status, S("completed"));
    CHECK_STR(checks[0].conclusion, S("success"));
    CHECK_EQ(checks[0].state, HOST_CHECK_PASSED);
    CHECK_EQ(checks[0].started, 1796895000);
    CHECK_EQ(checks[0].completed, 1796895010);
    CHECK_STR(checks[0].url, S("https://example.com/job/9101"));
    CHECK_STR(checks[0].job, S("9101"));
    CHECK_EQ(checks[1].id, 30000000001ull);
    CHECK_EQ(checks[1].state, HOST_CHECK_FAILED);
    CHECK_EQ(checks[1].job.len, 0);
    CHECK_EQ(checks[1].url.len, 0);
    CHECK_EQ(checks[2].state, HOST_CHECK_PENDING);
    CHECK_EQ(checks[2].conclusion.len, 0);
    CHECK_EQ(checks[2].started, 1796895000);
    CHECK_EQ(checks[2].completed, 0);
    CHECK_EQ(checks[3].state, HOST_CHECK_PENDING);
    CHECK_EQ(checks[4].state, HOST_CHECK_SKIPPED);
    CHECK_EQ(checks[5].state, HOST_CHECK_FAILED);
    CHECK_EQ(checks[6].id, 9007199254740992ull);

    HostCheckSummary s = hosting_check_summary(checks, count);
    CHECK_EQ(s.passed, 1);
    CHECK_EQ(s.failed, 2);
    CHECK_EQ(s.pending, 3);
    CHECK_EQ(s.skipped, 1);
    CHECK_STR(hosting_check_summary_text(a, s), S("1 passed, 2 failed, 3 pending, 1 skipped"));
    CHECK_STR(hosting_check_summary_text(a, (HostCheckSummary){.passed = 5, .failed = 1}),
              S("5 passed, 1 failed"));
    CHECK_STR(hosting_check_summary_text(a, (HostCheckSummary){.pending = 2}), S("2 pending"));
    CHECK_STR(hosting_check_summary_text(a, (HostCheckSummary){.skipped = 1}), S("1 skipped"));
    CHECK_STR(hosting_check_summary_text(a, (HostCheckSummary){0}), S("no checks"));
    s = hosting_check_summary(checks, 0);
    CHECK_EQ(s.passed + s.failed + s.pending + s.skipped, 0);

    CHECK_EQ(hosting_check_state(S("completed"), S("success")), HOST_CHECK_PASSED);
    CHECK_EQ(hosting_check_state(S("completed"), S("failure")), HOST_CHECK_FAILED);
    CHECK_EQ(hosting_check_state(S("completed"), S("cancelled")), HOST_CHECK_FAILED);
    CHECK_EQ(hosting_check_state(S("completed"), S("action_required")), HOST_CHECK_FAILED);
    CHECK_EQ(hosting_check_state(S("completed"), S("")), HOST_CHECK_FAILED);
    CHECK_EQ(hosting_check_state(S("completed"), S("neutral")), HOST_CHECK_SKIPPED);
    CHECK_EQ(hosting_check_state(S("completed"), S("skipped")), HOST_CHECK_SKIPPED);
    CHECK_EQ(hosting_check_state(S("completed"), S("stale")), HOST_CHECK_SKIPPED);
    CHECK_EQ(hosting_check_state(S("queued"), S("success")), HOST_CHECK_PENDING);
    CHECK_EQ(hosting_check_state(S("in_progress"), S("")), HOST_CHECK_PENDING);
    CHECK_EQ(hosting_check_state(S(""), S("")), HOST_CHECK_PENDING);

    // The total is never below what came, and a missing one is what came.
    CHECK(github_parse_checks(a,
                              S("{\"total_count\":0,\"check_runs\":[{\"id\":1,\"name\":\"a\"}]}"),
                              &checks, &count, &total, &error));
    CHECK_EQ(total, 1);
    CHECK(github_parse_checks(a, S("{\"check_runs\":[]}"), &checks, &count, &total, &error));
    CHECK_EQ(count + total, 0);
    CHECK(checks != NULL);
    CHECK(github_parse_checks(a, S("{\"total_count\":4294967295,\"check_runs\":[]}"), &checks,
                              &count, &total, &error));
    CHECK_EQ(total, 4294967295u);
    error = S("");
    CHECK(!github_parse_checks(a, S("{\"total_count\":3}"), &checks, &count, &total, &error));
    CHECK_STR(error, S("the answer holds no checks"));
    CHECK(checks == NULL);
    CHECK(!github_parse_checks(a, S("{\"check_runs\":{}}"), &checks, &count, &total, &error));
    error = S("");
    CHECK(!github_parse_checks(a, S("[]"), &checks, &count, &total, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    CHECK(!github_parse_checks(a, S("{\"check_runs\":["), &checks, &count, &total, NULL));

    ByteBuf b = {0};
    const char *open = "{\"total_count\":2,\"check_runs\":[";
    array_append(&b, (const u8 *)open, strlen(open));
    for (u32 i = 0; i < HOST_MAX_CHECKS + 2; i++) {
        Str item = str_fmt(a, "%s{\"id\":%u,\"name\":\"c\"}", i ? "," : "", i + 1);
        array_append(&b, (const u8 *)item.ptr, item.len);
    }
    array_append(&b, (const u8 *)"]}", 2);
    CHECK(github_parse_checks(a, (Str){(const char *)b.items, b.len}, &checks, &count, &total,
                              &error));
    CHECK_EQ(count, HOST_MAX_CHECKS);
    CHECK_EQ(total, HOST_MAX_CHECKS);
    array_free(&b);
    arena_free(a);
}

// --- a log made readable ------------------------------------------------------------------

// The log in a heap block of its own length, so that a byte read past its end is a sanitizer
// report rather than whatever followed it.
static Str clean_exact(Arena *a, const char *text) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    Str out = str_dup(a, hosting_log_clean(a, (Str){copy, n}));
    free(copy);
    return out;
}

TEST(hosting_log_clean_reads_nothing_past_the_log) {
    Arena *a = arena_new(0);
    CHECK_STR(clean_exact(a, "2026-01-31T12:00:00"), S("2026-01-31T12:00:00"));
    CHECK_STR(clean_exact(a, "2026-01-31T12:00:00.5"), S("2026-01-31T12:00:00.5"));
    CHECK_STR(clean_exact(a, "2026-01-31T12:00:00Z"), S(""));
    CHECK_STR(clean_exact(a, "X026-01-31T12:00:00Z x"), S("X026-01-31T12:00:00Z x"));
    CHECK_STR(clean_exact(a, "a\x1b"), S("a"));
    CHECK_STR(clean_exact(a, "a\x1b["), S("a"));
    CHECK_STR(clean_exact(a, "a\x1b[1"), S("a"));
    CHECK_STR(clean_exact(a, "a\x1b]t"), S("a"));
    CHECK_STR(clean_exact(a, "a\x1b]t\x1b"), S("a"));
    CHECK_STR(clean_exact(a, "abc"), S("abc"));
    CHECK_STR(clean_exact(a, "ab\n"), S("ab\n"));
    arena_free(a);
}

TEST(hosting_log_clean_drops_times_and_escapes) {
    Arena *a = arena_new(0);
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00.1234567Z make test\n"
                                     "2026-01-31T12:00:01Z \x1b[31;1mFAIL\x1b[0m a.c:3\r\n"
                                     "no time here\n")),
              S("make test\nFAIL a.c:3\nno time here\n"));
    // Only a whole time at the start of a line is one.
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00 x")), S("2026-01-31T12:00:00 x"));
    CHECK_STR(hosting_log_clean(a, S("x 2026-01-31T12:00:00Z y")), S("x 2026-01-31T12:00:00Z y"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Zx")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00.Z x")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00.5Zx")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00.5")), S("2026-01-31T12:00:00.5"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00.5 x")), S("2026-01-31T12:00:00.5 x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Z  x")), S(" x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31X12:00:00Z x")), S("2026-01-31X12:00:00Z x"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:0aZ x")), S("2026-01-31T12:00:0aZ x"));
    CHECK_STR(hosting_log_clean(a, S("##[group]")), S(""));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Z ##[error]Process completed\n")),
              S("Error: Process completed\n"));
    CHECK_STR(hosting_log_clean(a, S("##[warning]w\n##[notice]n\nx ##[error]y")),
              S("Warning: w\nNotice: n\nx ##[error]y"));
    CHECK_STR(hosting_log_clean(a, S("##[error]")), S("Error: "));
    CHECK_STR(hosting_log_clean(a, S("##[endgroup]\n##[endgroup]")), S(""));
    CHECK_STR(hosting_log_clean(a, S("x##[group]y\n")), S("x##[group]y\n"));
    CHECK_STR(hosting_log_clean(a, S(" \x7e\x7f\x20")), S(" ~ "));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Z")), S(""));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00")), S("2026-01-31T12:00:00"));
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Z ")), S(""));
    CHECK_STR(hosting_log_clean(a, S("2026+01-31T12:00:00Z x")), S("2026+01-31T12:00:00Z x"));
    CHECK_STR(hosting_log_clean(a, S("202a-01-31T12:00:00Z x")), S("202a-01-31T12:00:00Z x"));
    CHECK_STR(hosting_log_clean(a, S("")), S(""));
    CHECK_STR(hosting_log_clean(a, S("a\n\nb")), S("a\n\nb"));
    arena_free(a);
}

TEST(hosting_log_clean_groups_and_control_characters) {
    Arena *a = arena_new(0);
    CHECK_STR(hosting_log_clean(a, S("2026-01-31T12:00:00Z ##[group]Run make\nmake\n"
                                     "2026-01-31T12:00:00Z ##[endgroup]\nafter\n")),
              S("Run make\nmake\nafter\n"));
    CHECK_STR(hosting_log_clean(a, S("a\tb\x01\x7f\x1f c\x80\xc3\xa9")), S("a\tb c\x80\xc3\xa9"));
    // A title, ended by BEL or by ESC \, or by the end of the line when it has no end.
    CHECK_STR(hosting_log_clean(a, S("a\x1b]0;title\x07"
                                     "b")),
              S("ab"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b]0;title\x1b\\b")), S("ab"));
    // ESC that ends a title is a sequence of its own: it takes the byte after it.
    CHECK_STR(hosting_log_clean(a, S("a\x1b]0;title\x1b"
                                     "bc")),
              S("ac"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b]0;title\nb")), S("a\nb"));
    // Sequences cut short take what there is and no more.
    CHECK_STR(hosting_log_clean(a, S("a\x1b")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b[")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b[12")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b[12\nb")), S("a\nb"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b\nb")), S("a\nb"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b(Bb")), S("aBb") /* two bytes: ESC and one more */);
    CHECK_STR(hosting_log_clean(a, S("\x1b[?25l\x1b[2Kx\x1b[m")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[1@x")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[1\x7fx")), S("x"));
    // The bytes that end a CSI sequence are 0x40 to 0x7e; parameters are 0x20 to 0x3f.
    CHECK_STR(hosting_log_clean(a, S("\x1b[ ?0;9~x")), S("x"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[1\x1f"
                                     "x")),
              S("x"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[1\x80x")), S("\x80x"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[?x")), S(""));
    CHECK_STR(hosting_log_clean(a, S("\x1b[@@")), S("@"));
    CHECK_STR(hosting_log_clean(a, S("\x1b[A?")), S("?"));
    // A title closed by ESC at the very end, or by ESC followed by something else.
    CHECK_STR(hosting_log_clean(a, S("a\x1b]t\x1b")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b]t\x1bq")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1b]t\x07\x07z")), S("az"));
    CHECK_STR(hosting_log_clean(a, S("\x1b]")), S(""));
    CHECK_STR(hosting_log_clean(a, S("\x1b]\x07")), S(""));
    // Two bytes for any other escape, even at the end.
    CHECK_STR(hosting_log_clean(a, S("a\x1b=")), S("a"));
    CHECK_STR(hosting_log_clean(a, S("a\x1bMbc")), S("abc"));
    CHECK_STR(hosting_log_clean(a, S("\x1b\x1b[1mz")), S("[1mz"));
    arena_free(a);
}

// --- references in a log ----------------------------------------------------------------

// The references of a text as "path|line|col|matched text;".
static Str refs_of(Arena *a, const char *text) {
    HostLogRef *refs;
    Str s = str_from_cstr(text);
    u32 n = hosting_log_refs(a, s, &refs);
    Str out = S("");
    for (u32 i = 0; i < n; i++)
        out = str_fmt(a, "%.*s%.*s|%u|%u|%.*s;", STR_ARG(out), STR_ARG(refs[i].path), refs[i].line,
                      refs[i].col, STR_ARG(str_sub(s, refs[i].start, refs[i].end)));
    return out;
}

TEST(hosting_log_refs_finds_paths_with_lines) {
    Arena *a = arena_new(0);
    CHECK_STR(refs_of(a, "tests/test_collab.c:214: CHECK failed"),
              S("tests/test_collab.c|214|0|tests/test_collab.c:214;"));
    CHECK_STR(refs_of(a, "src/collab/session.c:88:14: warning: unused"),
              S("src/collab/session.c|88|14|src/collab/session.c:88:14;"));
    CHECK_STR(refs_of(a, "main.c:3"), S("main.c|3|0|main.c:3;"));
    CHECK_STR(refs_of(a, "a.c:1 b.h:2:3\nc/d:4"),
              S("a.c|1|0|a.c:1;b.h|2|3|b.h:2:3;c/d|4|0|c/d:4;"));
    CHECK_STR(refs_of(a, "at (src/app/main.c:120)"), S("src/app/main.c|120|0|src/app/main.c:120;"));
    CHECK_STR(refs_of(a, "\"src/a.c:7\","), S("src/a.c|7|0|src/a.c:7;"));
    CHECK_STR(refs_of(a, "see ./src/a.c:7."), S("src/a.c|7|0|./src/a.c:7;"));
    CHECK_STR(refs_of(a, "././a.c:7"), S("a.c|7|0|././a.c:7;"));
    CHECK_STR(refs_of(a, "../src/a.c:7"), S("../src/a.c|7|0|../src/a.c:7;"));
    CHECK_STR(refs_of(a, "/home/runner/work/w/w/src/a.c:7:2"),
              S("/home/runner/work/w/w/src/a.c|7|2|/home/runner/work/w/w/src/a.c:7:2;"));
    CHECK_STR(refs_of(a, "~/w/a.c:7"), S("~/w/a.c|7|0|~/w/a.c:7;"));
    CHECK_STR(refs_of(a, "node_modules/@types/x/index.d.ts:12:5"),
              S("node_modules/@types/x/index.d.ts|12|5|node_modules/@types/x/index.d.ts:12:5;"));
    CHECK_STR(refs_of(a, "my-file_2+x.test.js:1"),
              S("my-file_2+x.test.js|1|0|my-file_2+x.test.js:1;"));
    CHECK_STR(refs_of(a, ".gitignore:4"), S(".gitignore|4|0|.gitignore:4;"));
    CHECK_STR(refs_of(a, "src/Makefile:12"), S("src/Makefile|12|0|src/Makefile:12;"));
    CHECK_STR(refs_of(a, "a.c:12-14"), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:12: error"), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:12:"), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:12:x"), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:12:5:"), S("a.c|12|5|a.c:12:5;"));
    CHECK_STR(refs_of(a, "a.c:12:5."), S("a.c|12|5|a.c:12:5;"));
    CHECK_STR(refs_of(a, "a.c:12."), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:12.\n"), S("a.c|12|0|a.c:12;"));
    CHECK_STR(refs_of(a, "a.c:1234567:1234567"), S("a.c|1234567|1234567|a.c:1234567:1234567;"));
    CHECK_STR(refs_of(a, "a.c9:1"), S("a.c9|1|0|a.c9:1;"));
    CHECK_STR(refs_of(a, "1/a:1"), S("1/a|1|0|1/a:1;"));
    CHECK_STR(refs_of(a, "@a/b:1"), S("@a/b|1|0|@a/b:1;"));
    CHECK_STR(refs_of(a, "_a.c:1"), S("_a.c|1|0|_a.c:1;"));
    // Times of the log itself, then a reference.
    CHECK_STR(refs_of(a, "2026-12-10T10:16:10.0000000Z tests/test_collab.c:214: CHECK failed"),
              S("tests/test_collab.c|214|0|tests/test_collab.c:214;"));
    // A column of 0 or too long a one is no column, and then no reference either.
    CHECK_STR(refs_of(a, "a.c:12:0"), S(""));
    CHECK_STR(refs_of(a, "a.c:12:12345678"), S(""));
    arena_free(a);
}

TEST(hosting_log_refs_leaves_times_versions_and_urls) {
    Arena *a = arena_new(0);
    CHECK_STR(refs_of(a, ""), S(""));
    CHECK_STR(refs_of(a, "12:34:56"), S(""));
    CHECK_STR(refs_of(a, "2026-12-10T10:15:02.1234567Z make test"), S(""));
    CHECK_STR(refs_of(a, "at 10:15 and 2026/12/10:15"), S(""));
    CHECK_STR(refs_of(a, "clang version 17.0.6:1"), S(""));
    CHECK_STR(refs_of(a, "v1.2.3:4 1.2:3 go1.21:5"), S(""));
    CHECK_STR(refs_of(a, "localhost:8080 node:18 std::vector:3"), S(""));
    CHECK_STR(refs_of(a, "https://example.com/acme/widgets/blob/main/src/a.c:12"), S(""));
    CHECK_STR(refs_of(a, "http://localhost:8080/src/a.c:12"), S(""));
    CHECK_STR(refs_of(a, "git@example.org:22"), S(""));
    CHECK_STR(refs_of(a, "example.com:443/path"), S(""));
    CHECK_STR(refs_of(a, "a.c:0 a.c: a.c:x a.c:-1"), S(""));
    CHECK_STR(refs_of(a, "a.c:12345678"), S(""));
    CHECK_STR(refs_of(a, "a.c:12abc a.c:12_x a.c:12/x a.c:12.5 a.c:12.x"), S(""));
    CHECK_STR(refs_of(a, "a.c:1:2:3"), S(""));
    CHECK_STR(refs_of(a, "src//a.c:1 src/:1 src/a.:1 a.:1"), S(""));
    CHECK_STR(refs_of(a, "-o/a.c:1 +b/a.c:1"), S(""));
    CHECK_STR(refs_of(a, "Makefile:12 README:3 a.1:2 a.c-x:3 a.c+:1 a.c~:1"), S(""));
    CHECK_STR(refs_of(a, "./:1 .:1 ..:1 /:1"), S(""));
    CHECK_STR(refs_of(a, "a.c"), S(""));
    CHECK_STR(refs_of(a, "a.c:"), S(""));
    CHECK_STR(refs_of(a, ":a.c:1"), S(""));
    CHECK_STR(refs_of(a, "x.y@z.c:1"), S(""));
    // What follows a refused run is still looked at.
    CHECK_STR(refs_of(a, "12:34:56 a.c:1"), S("a.c|1|0|a.c:1;"));
    CHECK_STR(refs_of(a, "a.c:0 b.c:1"), S("b.c|1|0|b.c:1;"));
    CHECK_STR(refs_of(a, "a.c:1x b.c:1"), S("b.c|1|0|b.c:1;"));

    // A path of 512 bytes is the longest.
    char text[600];
    memset(text, 'p', sizeof text);
    memcpy(text + 520, ".c:9", 5);
    HostLogRef *refs;
    CHECK_EQ(hosting_log_refs(a, str_from_cstr(text + 522 - 512), &refs), 1);
    CHECK_EQ(refs[0].path.len, 512);
    CHECK_EQ(hosting_log_refs(a, str_from_cstr(text + 522 - 513), &refs), 0);
    CHECK(refs != NULL);

    // No more than the bound are kept.
    ByteBuf b = {0};
    for (u32 i = 0; i < HOST_MAX_LOG_REFS + 10; i++) array_append(&b, (const u8 *)"a.c:1 ", 6);
    CHECK_EQ(hosting_log_refs(a, (Str){(const char *)b.items, b.len}, &refs), HOST_MAX_LOG_REFS);
    CHECK_EQ(refs[HOST_MAX_LOG_REFS - 1].start, (HOST_MAX_LOG_REFS - 1) * 6);
    array_free(&b);
    arena_free(a);
}

// --- comments and threads ------------------------------------------------------------------

static const char k_comments_json[] =
    "[{\"id\":501,\"path\":\"src/collab/session.c\",\"line\":88,\"start_line\":null,"
    "\"side\":\"RIGHT\",\"body\":\"`left` is\\nnever read.\",\"user\":{\"login\":\"ada\"},"
    "\"created_at\":\"2026-12-10T09:30:00Z\",\"commit_id\":\"" SHA "\","
    "\"html_url\":\"https://example.com/c/501\"},"
    "{\"id\":502,\"path\":\"src/collab/session.c\",\"line\":88,\"side\":\"RIGHT\","
    "\"body\":\"Removed.\",\"user\":{\"login\":\"grace\"},\"in_reply_to_id\":501},"
    "{\"id\":503,\"path\":\"src/collab/net.c\",\"line\":124,\"start_line\":120,"
    "\"side\":\"LEFT\",\"body\":\"Why?\",\"user\":{\"login\":\"linus\"}},"
    "{\"path\":\"no id\",\"line\":1},{\"id\":9,\"line\":1},{\"id\":10,\"path\":\"\"},3,"
    "{\"id\":504,\"path\":\"old.c\",\"line\":null,\"side\":\"left\",\"in_reply_to_id\":503},"
    "{\"id\":505,\"path\":\"src/collab/session.c\",\"line\":100000000,\"start_line\":100000001,"
    "\"in_reply_to_id\":502}]";

TEST(hosting_comments_are_read_and_grouped) {
    Arena *a = arena_new(0);
    HostComment *c;
    u32 count;
    Str error = S("");
    CHECK(github_parse_comments(a, S(k_comments_json), &c, &count, &error));
    CHECK_EQ(count, 5);
    CHECK_EQ(c[0].id, 501);
    CHECK_EQ(c[0].in_reply_to, 0);
    CHECK_STR(c[0].path, S("src/collab/session.c"));
    CHECK_EQ(c[0].line, 88);
    CHECK_EQ(c[0].start_line, 0);
    CHECK_EQ(c[0].side, HOST_SIDE_RIGHT);
    CHECK_STR(c[0].body, S("`left` is\nnever read."));
    CHECK_STR(c[0].author, S("ada"));
    CHECK_EQ(c[0].created, 1796895000);
    CHECK_STR(c[0].commit_id, S(SHA));
    CHECK_STR(c[0].url, S("https://example.com/c/501"));
    CHECK_EQ(c[1].in_reply_to, 501);
    CHECK_EQ(c[1].created, 0);
    CHECK_EQ(c[2].line, 124);
    CHECK_EQ(c[2].start_line, 120);
    CHECK_EQ(c[2].side, HOST_SIDE_LEFT);
    // A comment whose line is gone has none; a side is spelled as the service spells it.
    CHECK_EQ(c[3].id, 504);
    CHECK_EQ(c[3].line, 0);
    CHECK_EQ(c[3].side, HOST_SIDE_RIGHT);
    CHECK_EQ(c[4].line, 100000000);
    CHECK_EQ(c[4].start_line, 0);

    HostThread *threads;
    u32 n = hosting_threads(a, c, count, &threads);
    CHECK_EQ(n, 2);
    CHECK_EQ(threads[0].count, 3);
    CHECK(threads[0].comments[0] == &c[0]);
    CHECK(threads[0].comments[1] == &c[1]);
    // A reply to a reply is of the thread the first one started.
    CHECK(threads[0].comments[2] == &c[4]);
    CHECK_EQ(threads[1].count, 2);
    CHECK(threads[1].comments[0] == &c[2]);
    CHECK(threads[1].comments[1] == &c[3]);
    CHECK(!threads[0].resolved);
    CHECK_EQ(threads[0].node_id.len, 0);

    HostThreadState states[] = {
        {S("PRRT_b"), 503, false},     {S("PRRT_other"), 777, true}, {S("PRRT_a"), 501, true},
        {S("PRRT_again"), 501, false}, {S("PRRT_reply"), 502, true},
    };
    hosting_threads_apply(threads, n, states, ARRAY_LEN(states));
    CHECK_STR(threads[0].node_id, S("PRRT_a"));
    CHECK(threads[0].resolved);
    CHECK_STR(threads[1].node_id, S("PRRT_b"));
    CHECK(!threads[1].resolved);
    // The last state is looked at too, and a thread without one keeps what it had.
    threads[0].node_id = S("");
    hosting_threads_apply(threads, n, &states[2], 1);
    CHECK_STR(threads[0].node_id, S("PRRT_a"));
    CHECK_STR(threads[1].node_id, S("PRRT_b"));
    hosting_threads_apply(threads, n, states, 0);
    CHECK_STR(threads[1].node_id, S("PRRT_b"));

    CHECK(github_parse_comments(a, S("[]"), &c, &count, &error));
    CHECK_EQ(count, 0);
    CHECK(c != NULL);
    CHECK_EQ(hosting_threads(a, c, 0, &threads), 0);
    CHECK(threads != NULL);
    CHECK(!github_parse_comments(a, S("{}"), &c, &count, &error));
    CHECK(c == NULL);
    CHECK(!github_parse_comments(a, S("[{"), &c, &count, NULL));

    HostComment one;
    CHECK(github_parse_comment(a, S("{\"id\":601,\"path\":\"a.c\",\"line\":3,\"body\":\"x\"}"),
                               &one, &error));
    CHECK_EQ(one.id, 601);
    CHECK_EQ(one.line, 3);
    error = S("");
    CHECK(!github_parse_comment(a, S("{\"id\":601,\"line\":3}"), &one, &error));
    CHECK_STR(error, S("the answer is not a comment"));
    CHECK_EQ(one.id, 0);
    CHECK(!github_parse_comment(a, S("[]"), &one, &error));
    CHECK(!github_parse_comment(a, S("{"), &one, NULL));
    arena_free(a);
}

TEST(hosting_threads_survive_odd_replies) {
    Arena *a = arena_new(0);
    // A reply before its parent, a reply to itself, a pair answering each other, a reply to
    // nothing, a repeated id: each comment is in exactly one thread.
    HostComment c[] = {
        {.id = 2, .in_reply_to = 1}, {.id = 1},
        {.id = 3, .in_reply_to = 3}, {.id = 4, .in_reply_to = 5},
        {.id = 5, .in_reply_to = 4}, {.id = 6, .in_reply_to = 99},
        {.id = 1, .in_reply_to = 2}, {.id = 7, .in_reply_to = 1},
    };
    HostThread *t;
    u32 n = hosting_threads(a, c, ARRAY_LEN(c), &t);
    CHECK_EQ(n, 5);
    CHECK_EQ(t[0].count, 2); // 2, then the second "1" that answers it
    CHECK(t[0].comments[0] == &c[0]);
    CHECK(t[0].comments[1] == &c[6]);
    CHECK_EQ(t[1].count, 2); // 1 and 7
    CHECK(t[1].comments[0] == &c[1]);
    CHECK(t[1].comments[1] == &c[7]);
    CHECK_EQ(t[2].count, 1);
    CHECK_EQ(t[3].count, 2); // 4, then 5 that answers it
    CHECK(t[3].comments[0] == &c[3]);
    CHECK(t[3].comments[1] == &c[4]);
    CHECK_EQ(t[4].count, 1);
    CHECK(t[4].comments[0] == &c[5]);
    arena_free(a);
}

#define GRAPHQL_OPEN "{\"data\":{\"repository\":{\"pullRequest\":{"
#define GRAPHQL_CLOSE "}}}}"

TEST(hosting_thread_states_and_viewed_files_are_read) {
    Arena *a = arena_new(0);
    HostThreadState *states;
    u32 count;
    Str next, error = S("");
    Str json = S(GRAPHQL_OPEN
                 "\"reviewThreads\":{\"pageInfo\":{\"hasNextPage\":true,\"endCursor\":\"c2\"},"
                 "\"nodes\":[{\"id\":\"PRRT_a\",\"isResolved\":true,"
                 "\"comments\":{\"nodes\":[{\"databaseId\":501},{\"databaseId\":502}]}},"
                 "{\"id\":\"PRRT_b\",\"isResolved\":false,\"comments\":{\"nodes\":[]}},"
                 "{\"isResolved\":true},{\"id\":\"\"},null]}" GRAPHQL_CLOSE);
    CHECK(github_parse_thread_states(a, json, &states, &count, &next, &error));
    CHECK_EQ(count, 2);
    CHECK_STR(states[0].node_id, S("PRRT_a"));
    CHECK(states[0].resolved);
    CHECK_EQ(states[0].first_comment, 501);
    CHECK_STR(states[1].node_id, S("PRRT_b"));
    CHECK(!states[1].resolved);
    CHECK_EQ(states[1].first_comment, 0);
    CHECK_STR(next, S("c2"));
    // The last page names no next one, whatever cursor it carries.
    CHECK(github_parse_thread_states(
        a,
        S(GRAPHQL_OPEN "\"reviewThreads\":{\"pageInfo\":{\"hasNextPage\":false,\"endCursor\":"
                       "\"c2\"},\"nodes\":[]}" GRAPHQL_CLOSE),
        &states, &count, &next, &error));
    CHECK_EQ(count + next.len, 0);
    CHECK(states != NULL);
    CHECK(github_parse_thread_states(
        a, S(GRAPHQL_OPEN "\"reviewThreads\":{\"nodes\":[]}" GRAPHQL_CLOSE), &states, &count, &next,
        &error));
    CHECK_EQ(next.len, 0);
    // A cursor too long to be one ends the pages.
    char *big = arena_push(a, HOST_MAX_NAME + 1, 1);
    memset(big, 'c', HOST_MAX_NAME + 1);
    const char *fmt = GRAPHQL_OPEN "\"reviewThreads\":{\"pageInfo\":{\"hasNextPage\":true,"
                                   "\"endCursor\":\"%.*s\"},\"nodes\":[]}" GRAPHQL_CLOSE;
    CHECK(github_parse_thread_states(a, str_fmt(a, fmt, HOST_MAX_NAME, big), &states, &count, &next,
                                     &error));
    CHECK_EQ(next.len, HOST_MAX_NAME);
    CHECK(github_parse_thread_states(a, str_fmt(a, fmt, HOST_MAX_NAME + 1, big), &states, &count,
                                     &next, &error));
    CHECK_EQ(next.len, 0);

    error = S("");
    CHECK(!github_parse_thread_states(a, S(GRAPHQL_OPEN "\"reviewThreads\":{}" GRAPHQL_CLOSE),
                                      &states, &count, &next, &error));
    CHECK_STR(error, S("the answer holds no threads"));
    CHECK(states == NULL);
    CHECK(!github_parse_thread_states(
        a, S(GRAPHQL_OPEN "\"reviewThreads\":{\"nodes\":{}}" GRAPHQL_CLOSE), &states, &count, &next,
        &error));
    error = S("");
    CHECK(!github_parse_thread_states(a, S("{\"data\":{\"repository\":{\"pullRequest\":null}}}"),
                                      &states, &count, &next, &error));
    CHECK_STR(error, S("there is no such pull request"));
    CHECK(!github_parse_thread_states(a, S("{\"data\":{\"repository\":{\"pullRequest\":[]}}}"),
                                      &states, &count, &next, &error));
    CHECK(!github_parse_thread_states(
        a,
        S("{\"data\":null,\"errors\":[{\"message\":\"Could not\\nresolve\"},{\"message\":\"x\"}]}"),
        &states, &count, &next, &error));
    CHECK_STR(error, S("the service refused: Could not resolve"));
    // Errors win over data that came with them.
    CHECK(!github_parse_thread_states(
        a,
        S("{\"data\":{\"repository\":{\"pullRequest\":{\"reviewThreads\":{\"nodes\":[]}}}},"
          "\"errors\":[{\"message\":\"partial\"}]}"),
        &states, &count, &next, &error));
    CHECK_STR(error, S("the service refused: partial"));
    error = S("");
    CHECK(!github_parse_thread_states(a, S("{\"data\":7}"), &states, &count, &next, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    CHECK(!github_parse_thread_states(a, S("{}"), &states, &count, &next, NULL));
    CHECK(!github_parse_thread_states(a, S("[]"), &states, &count, &next, NULL));

    HostFileView *files;
    Str node;
    json = S(GRAPHQL_OPEN
             "\"id\":\"PR_node15\",\"files\":{\"pageInfo\":{\"hasNextPage\":true,"
             "\"endCursor\":\"c3\"},\"nodes\":["
             "{\"path\":\"src/a.c\",\"viewerViewedState\":\"VIEWED\"},"
             "{\"path\":\"src/b.c\",\"viewerViewedState\":\"UNVIEWED\"},"
             "{\"path\":\"src/c.c\",\"viewerViewedState\":\"DISMISSED\"},"
             "{\"path\":\"src/d.c\",\"viewerViewedState\":\"viewed\"},"
             "{\"path\":\"src/e.c\"},{\"viewerViewedState\":\"VIEWED\"},7]}" GRAPHQL_CLOSE);
    CHECK(github_parse_viewed(a, json, &files, &count, &node, &next, &error));
    CHECK_EQ(count, 5);
    CHECK_STR(files[0].path, S("src/a.c"));
    CHECK_EQ(files[0].state, HOST_VIEWED);
    CHECK_EQ(files[1].state, HOST_UNVIEWED);
    CHECK_EQ(files[2].state, HOST_VIEWED_DISMISSED);
    CHECK_EQ(files[3].state, HOST_UNVIEWED);
    CHECK_EQ(files[4].state, HOST_UNVIEWED);
    CHECK_STR(node, S("PR_node15"));
    CHECK_STR(next, S("c3"));
    error = S("");
    CHECK(!github_parse_viewed(a, S(GRAPHQL_OPEN "\"id\":\"PR_1\",\"files\":null" GRAPHQL_CLOSE),
                               &files, &count, &node, &next, &error));
    CHECK_STR(error, S("the answer holds no files"));
    CHECK_EQ(node.len + next.len + count, 0);
    CHECK(files == NULL);
    CHECK(!github_parse_viewed(a, S(GRAPHQL_OPEN "\"files\":{\"nodes\":7}" GRAPHQL_CLOSE), &files,
                               &count, &node, &next, &error));
    CHECK(!github_parse_viewed(a, S("{\"errors\":[{\"message\":\"no\"}]}"), &files, &count, &node,
                               &next, NULL));
    CHECK(github_parse_viewed(a, S(GRAPHQL_OPEN "\"files\":{\"nodes\":[]}" GRAPHQL_CLOSE), &files,
                              &count, &node, &next, &error));
    CHECK(files != NULL);

    ByteBuf b = {0};
    const char *open = GRAPHQL_OPEN "\"files\":{\"nodes\":[";
    array_append(&b, (const u8 *)open, strlen(open));
    for (u32 i = 0; i < HOST_MAX_FILES + 2; i++) {
        Str item = str_fmt(a, "%s{\"path\":\"f%u\"}", i ? "," : "", i);
        array_append(&b, (const u8 *)item.ptr, item.len);
    }
    const char *close = "]}" GRAPHQL_CLOSE;
    array_append(&b, (const u8 *)close, strlen(close));
    CHECK(github_parse_viewed(a, (Str){(const char *)b.items, b.len}, &files, &count, &node, &next,
                              &error));
    CHECK_EQ(count, HOST_MAX_FILES);
    array_free(&b);

    CHECK(github_parse_done(a, S("{\"data\":{\"resolveReviewThread\":{}}}"), &error));
    CHECK(github_parse_done(a, S("{\"data\":{},\"errors\":[]}"), &error));
    CHECK(github_parse_done(a, S("{\"data\":{},\"errors\":\"none\"}"), &error));
    CHECK(!github_parse_done(a, S("{\"data\":null,\"errors\":[{\"message\":\"no such node\"}]}"),
                             &error));
    CHECK_STR(error, S("the service refused: no such node"));
    CHECK(!github_parse_done(a, S("{\"data\":null}"), &error));
    CHECK(!github_parse_done(a, S("{\"errors\":[7]}"), &error));
    CHECK_STR(error, S("the service refused: "));
    CHECK(!github_parse_done(a, S("{}"), NULL));
    CHECK(!github_parse_done(a, S("nonsense"), NULL));

    u64 id;
    CHECK(github_parse_review(a, S("{\"id\":7001,\"state\":\"APPROVED\"}"), &id, &error));
    CHECK_EQ(id, 7001);
    error = S("");
    CHECK(!github_parse_review(a, S("{\"state\":\"APPROVED\"}"), &id, &error));
    CHECK_STR(error, S("the answer is not a review"));
    CHECK_EQ(id, 0);
    CHECK(!github_parse_review(a, S("[7001]"), &id, NULL));
    arena_free(a);
}

// --- against the scripted service ------------------------------------------------------------

typedef struct Fake {
    Process *process;
    Arena *arena;
    HostClient client;
    char log[64];
} Fake;

static Fake fake_start(void) {
    Fake f = {.arena = arena_new(MB(1))};
    snprintf(f.log, sizeof f.log, "/tmp/wye-hosting-log-XXXXXX");
    CHECK(test_temp_file(f.log));
    char *argv[] = {WYE_FAKE_GITHUB, "--log", f.log, NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    for (int i = 0;
         f.process && i < 5000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    int port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    CHECK(port > 0);
    array_free(&out);
    f.client = (HostClient){.api_base = str_fmt(f.arena, "http://127.0.0.1:%d", port),
                            .token = S(TOKEN),
                            .owner = S("acme"),
                            .repo = S("widgets"),
                            .timeout_ms = 20000};
    return f;
}

// What the service was asked, a line a request.
static Str fake_asked(Fake *f) {
    Str log = S("");
    os_read_file(f->arena, f->log, &log);
    return log;
}

static void fake_stop(Fake *f) {
    // The token never reaches what the service writes down.
    CHECK(str_find(fake_asked(f), S(TOKEN)) == STR_NPOS);
    process_stop(f->process, 500);
    os_remove_file(f->log);
    arena_free(f->arena);
}

static bool asked(Fake *f, const char *line) {
    Str log = fake_asked(f);
    Str want = str_fmt(f->arena, "%s\n", line);
    return str_starts_with(log, want) ||
           str_find(log, str_fmt(f->arena, "\n%s\n", line)) != STR_NPOS;
}

TEST(hosting_fetch_user_and_pull_requests) {
    Fake f = fake_start();
    Arena *a = f.arena;
    Str login, error = S("");
    CHECK(hosting_fetch_user(a, &f.client, &login, &error));
    CHECK_STR(login, S("ada"));
    CHECK_EQ(error.len, 0);
    CHECK(asked(&f, "GET /user auth=yes "));

    HostPull *pulls;
    u32 count;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(pulls[0].number, 15);
    CHECK_STR(pulls[0].title, S("Fix the session handshake"));
    CHECK_STR(pulls[0].author, S("grace"));
    CHECK_STR(pulls[0].head_ref, S("fix-handshake"));
    CHECK_STR(pulls[0].head_sha, S(SHA));
    CHECK_STR(pulls[0].base_ref, S("main"));
    CHECK_STR(pulls[0].node_id, S("PR_node15"));
    CHECK_EQ(pulls[0].body.len, 0);
    CHECK_EQ(pulls[0].updated, 1796895000);
    CHECK_EQ(pulls[0].reviewer_count, 1);
    CHECK(!pulls[0].draft);
    CHECK_EQ(pulls[1].number, 12);
    CHECK_EQ(pulls[2].number, 17);
    CHECK(pulls[2].draft);
    CHECK_EQ(hosting_pull_kind(&pulls[0], login), HOST_PULL_TO_REVIEW);
    CHECK_EQ(hosting_pull_kind(&pulls[1], login), HOST_PULL_MINE);
    CHECK_EQ(hosting_pull_kind(&pulls[2], login), HOST_PULL_OTHER);
    CHECK(asked(&f, "GET /repos/acme/widgets/pulls?state=open&sort=updated&direction=desc"
                    "&per_page=100&page=1 auth=yes "));

    // The same in pages of two, and of three, which asks for an empty page to know the end.
    f.client.page = 2;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(pulls[2].number, 17);
    CHECK(asked(&f, "GET /repos/acme/widgets/pulls?state=open&sort=updated&direction=desc"
                    "&per_page=2&page=2 auth=yes "));
    CHECK(!asked(&f, "GET /repos/acme/widgets/pulls?state=open&sort=updated&direction=desc"
                     "&per_page=2&page=3 auth=yes "));
    f.client.page = 3;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK(asked(&f, "GET /repos/acme/widgets/pulls?state=open&sort=updated&direction=desc"
                    "&per_page=3&page=2 auth=yes "));
    f.client.page = 1;
    CHECK(hosting_fetch_pulls(a, &f.client, &pulls, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(pulls[1].number, 12);
    f.client.page = 0;

    HostPull pull;
    CHECK(hosting_fetch_pull(a, &f.client, 15, &pull, &error));
    CHECK_EQ(pull.number, 15);
    CHECK(str_starts_with(pull.body, S("The guest sent its hello")));
    CHECK(str_find(pull.body, S("\n\nFixes")) != STR_NPOS);
    CHECK_STR(pull.url, S("https://example.com/acme/widgets/pull/15"));
    CHECK(!hosting_fetch_pull(a, &f.client, 99, &pull, &error));
    CHECK_STR(error, S("404: Not Found"));
    CHECK_EQ(pull.number, 0);
    error = S("");
    CHECK(!hosting_fetch_pull(a, &f.client, 0, &pull, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));
    fake_stop(&f);
}

TEST(hosting_fetch_checks_and_their_summary) {
    Fake f = fake_start();
    Arena *a = f.arena;
    HostCheck *checks;
    u32 count;
    Str error = S("");
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA), &checks, &count, &error));
    CHECK_EQ(count, 6);
    CHECK_EQ(checks[5].id, 9106);
    CHECK_STR(checks[5].name, S("test (ubuntu, clang)"));
    CHECK_EQ(checks[5].state, HOST_CHECK_FAILED);
    CHECK_STR(checks[5].job, S("9106"));
    CHECK_STR(hosting_check_summary_text(a, hosting_check_summary(checks, count)),
              S("5 passed, 1 failed"));
    // In pages: of four (a short second page), of three (the total ends it), of one.
    f.client.page = 4;
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA), &checks, &count, &error));
    CHECK_EQ(count, 6);
    CHECK_EQ(checks[4].id, 9105);
    f.client.page = 3;
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA), &checks, &count, &error));
    CHECK_EQ(count, 6);
    CHECK(asked(&f,
                "GET /repos/acme/widgets/commits/" SHA "/check-runs?per_page=3&page=2 auth=yes "));
    CHECK(!asked(&f,
                 "GET /repos/acme/widgets/commits/" SHA "/check-runs?per_page=3&page=3 auth=yes "));
    f.client.page = 1;
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA), &checks, &count, &error));
    CHECK_EQ(count, 6);
    CHECK_EQ(checks[5].id, 9106);
    f.client.page = 0;

    CHECK(hosting_fetch_checks(a, &f.client, S("c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3"), &checks,
                               &count, &error));
    CHECK_STR(hosting_check_summary_text(a, hosting_check_summary(checks, count)), S("2 pending"));
    CHECK_EQ(checks[0].completed, 0);
    CHECK(checks[0].started > 0);
    CHECK_EQ(checks[1].started, 0);
    CHECK(hosting_fetch_checks(a, &f.client, S("dddddddd"), &checks, &count, &error));
    CHECK_EQ(count, 0);
    CHECK(!hosting_fetch_checks(a, &f.client, S("not a sha"), &checks, &count, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    // A job run again is pending.
    CHECK(hosting_rerun_job(a, &f.client, S("9106"), &error));
    CHECK(asked(&f, "POST /repos/acme/widgets/actions/jobs/9106/rerun auth=yes "));
    CHECK(hosting_fetch_checks(a, &f.client, S(SHA), &checks, &count, &error));
    CHECK_STR(hosting_check_summary_text(a, hosting_check_summary(checks, count)),
              S("5 passed, 1 pending"));
    CHECK(!hosting_rerun_job(a, &f.client, S("4242"), &error));
    CHECK_STR(error, S("404: Not Found"));
    error = S("");
    CHECK(!hosting_rerun_job(a, &f.client, S(""), &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));
    fake_stop(&f);
}

TEST(hosting_fetch_job_log_follows_the_redirect_without_the_token) {
    Fake f = fake_start();
    Arena *a = f.arena;
    Str log, error = S("");
    bool truncated = true;
    CHECK(hosting_fetch_job_log(a, &f.client, S("9106"), &log, &truncated, &error));
    CHECK(!truncated);
    CHECK(str_starts_with(log, S("2026-12-10T10:15:02.1234567Z ##[group]Run make test\n")));
    CHECK(str_ends_with(log, S("Process completed with exit code 1.\n")));
    CHECK(asked(&f, "GET /repos/acme/widgets/actions/jobs/9106/logs auth=yes "));
    CHECK(asked(&f, "GET /blob/9106 auth=no "));

    HostLogRef *refs;
    u32 n = hosting_log_refs(a, log, &refs);
    CHECK_EQ(n, 3);
    CHECK_STR(refs[0].path, S("src/collab/session.c"));
    CHECK_EQ(refs[0].line, 88);
    CHECK_EQ(refs[0].col, 14);
    CHECK_STR(refs[1].path, S("tests/test_collab.c"));
    CHECK_EQ(refs[1].line, 214);
    CHECK_STR(str_sub(log, refs[1].start, refs[1].end), S("tests/test_collab.c:214"));
    CHECK_EQ(refs[2].line, 230);

    // Of a log larger than is kept, the end, from the start of a line.
    CHECK(hosting_fetch_job_log(a, &f.client, S("9199"), &log, &truncated, &error));
    CHECK(truncated);
    CHECK(log.len <= HOST_MAX_LOG);
    CHECK(log.len > HOST_MAX_LOG - 100);
    CHECK(str_starts_with(log, S("2026-12-10T10:00:00.0000000Z line 00")));
    CHECK(str_ends_with(log, S("of a long log\nthe last line\n")));
    // The flag may be left out.
    CHECK(hosting_fetch_job_log(a, &f.client, S("9101"), &log, NULL, &error));
    CHECK_STR(log, S("2026-12-10T10:15:02.0000000Z ok\n"));

    truncated = true;
    CHECK(!hosting_fetch_job_log(a, &f.client, S("4242"), &log, &truncated, &error));
    CHECK_STR(error, S("404: Not Found"));
    CHECK_EQ(log.len, 0);
    CHECK(!truncated);
    error = S("");
    CHECK(!hosting_fetch_job_log(a, &f.client, S(""), &log, NULL, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    // Only an answer that is text follows a redirect: asked for as JSON, it is the answer.
    HostRequest req;
    HostResponse res;
    CHECK(github_req_job_log(a, &f.client, 9106, &req));
    req.text = false;
    CHECK(hosting_send(a, &f.client, &req, &res, &error));
    CHECK_EQ(res.status, 302);
    CHECK_EQ(res.body.len, 0);
    CHECK(!res.truncated);
    fake_stop(&f);
}

TEST(hosting_fetch_threads_and_resolve_them) {
    Fake f = fake_start();
    Arena *a = f.arena;
    HostThread *t;
    u32 count;
    Str error = S("");
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 3);
    CHECK_EQ(t[0].count, 2);
    CHECK_EQ(t[0].comments[0]->id, 501);
    CHECK_EQ(t[0].comments[1]->id, 502);
    CHECK_STR(t[0].comments[1]->author, S("grace"));
    CHECK_STR(t[0].node_id, S("PRRT_resolved1"));
    CHECK(t[0].resolved);
    CHECK_EQ(t[1].count, 2);
    CHECK_EQ(t[1].comments[0]->id, 503);
    CHECK_EQ(t[1].comments[0]->line, 124);
    CHECK_EQ(t[1].comments[0]->start_line, 120);
    CHECK_EQ(t[1].comments[1]->id, 505);
    CHECK_STR(t[1].node_id, S("PRRT_open1"));
    CHECK(!t[1].resolved);
    CHECK_EQ(t[2].count, 1);
    CHECK_EQ(t[2].comments[0]->side, HOST_SIDE_LEFT);
    CHECK_STR(t[2].comments[0]->path, S("src/collab/net.c"));
    CHECK_STR(t[2].comments[0]->commit_id, S(SHA));
    CHECK(t[2].comments[0]->created > 0);
    CHECK_STR(t[2].node_id, S("PRRT_open2"));

    // The same in pages of two, of one and of five.
    for (u32 page = 1; page <= 5; page += page == 2 ? 3 : 1) {
        f.client.page = page;
        CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
        CHECK_EQ(count, 3);
        CHECK_EQ(t[1].count, 2);
        CHECK_EQ(t[1].comments[1]->id, 505);
        CHECK_STR(t[2].node_id, S("PRRT_open2"));
        CHECK(t[0].resolved);
    }
    f.client.page = 0;

    CHECK(hosting_resolve_thread(a, &f.client, 15, S("PRRT_open1"), true, &error));
    CHECK(hosting_resolve_thread(a, &f.client, 15, S("PRRT_resolved1"), false, &error));
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK(!t[0].resolved);
    CHECK(t[1].resolved);
    CHECK(!t[2].resolved);
    CHECK(str_find(fake_asked(&f), S("\"variables\":{\"id\":\"PRRT_open1\"}")) != STR_NPOS);
    CHECK(!hosting_resolve_thread(a, &f.client, 15, S("PRRT_nothing"), true, &error));
    CHECK_STR(error,
              S("the service refused: Could not resolve to a node with the global id given."));
    error = S("");
    CHECK(!hosting_resolve_thread(a, &f.client, 15, S(""), true, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    // A pull request without comments has no threads, and its states are not asked for.
    Str before = fake_asked(&f);
    CHECK(hosting_fetch_threads(a, &f.client, 17, &t, &count, &error));
    CHECK_EQ(count, 0);
    Str after = fake_asked(&f);
    CHECK(str_find(str_sub(after, before.len, after.len), S("/graphql")) == STR_NPOS);
    CHECK(!hosting_fetch_threads(a, &f.client, 99, &t, &count, &error));
    CHECK_STR(error, S("404: Not Found"));
    CHECK(t == NULL);
    error = S("");
    CHECK(!hosting_fetch_threads(a, &f.client, 0, &t, &count, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));
    fake_stop(&f);
}

TEST(hosting_viewed_files_are_read_and_marked) {
    Fake f = fake_start();
    Arena *a = f.arena;
    HostFileView *files;
    u32 count;
    Str node, error = S("");
    CHECK(hosting_fetch_viewed(a, &f.client, 15, &files, &count, &node, &error));
    CHECK_EQ(count, 3);
    CHECK_STR(node, S("PR_node15"));
    CHECK_STR(files[0].path, S("src/collab/session.c"));
    CHECK_EQ(files[0].state, HOST_VIEWED);
    CHECK_STR(files[1].path, S("src/collab/net.c"));
    CHECK_EQ(files[1].state, HOST_UNVIEWED);
    CHECK_STR(files[2].path, S("tests/test_collab.c"));
    CHECK_EQ(files[2].state, HOST_VIEWED_DISMISSED);
    for (u32 page = 1; page <= 3; page++) {
        f.client.page = page;
        CHECK(hosting_fetch_viewed(a, &f.client, 15, &files, &count, &node, &error));
        CHECK_EQ(count, 3);
        CHECK_STR(files[2].path, S("tests/test_collab.c"));
        CHECK_STR(node, S("PR_node15"));
    }
    f.client.page = 0;

    CHECK(hosting_set_viewed(a, &f.client, node, S("src/collab/net.c"), true, &error));
    CHECK(hosting_set_viewed(a, &f.client, node, S("src/collab/session.c"), false, &error));
    CHECK(hosting_fetch_viewed(a, &f.client, 15, &files, &count, &node, &error));
    CHECK_EQ(files[0].state, HOST_UNVIEWED);
    CHECK_EQ(files[1].state, HOST_VIEWED);
    CHECK(str_find(fake_asked(&f),
                   S("\"variables\":{\"id\":\"PR_node15\",\"path\":\"src/collab/net.c\"}")) !=
          STR_NPOS);
    CHECK(!hosting_set_viewed(a, &f.client, node, S("src/nothing.c"), true, &error));
    CHECK_STR(error, S("the service refused: Could not resolve file for path."));
    error = S("");
    CHECK(!hosting_set_viewed(a, &f.client, S(""), S("a.c"), true, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    CHECK(!hosting_fetch_viewed(a, &f.client, 99, &files, &count, &node, &error));
    CHECK(str_starts_with(error, S("the service refused: Could not resolve to a PullRequest")));
    CHECK_EQ(count + node.len, 0);
    CHECK(files == NULL);
    error = S("");
    CHECK(!hosting_fetch_viewed(a, &f.client, 0, &files, &count, &node, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));
    fake_stop(&f);
}

TEST(hosting_submit_review_and_reply) {
    Fake f = fake_start();
    Arena *a = f.arena;
    Str error = S("");
    HostDraftComment drafts[] = {
        {.path = S("tests/test_collab.c"), .body = S("This now fails."), .line = 214},
        {.path = S("src/collab/net.c"),
         .body = S("And these?"),
         .line = 44,
         .start_line = 40,
         .side = HOST_SIDE_LEFT},
    };
    HostReview review = {.commit_id = S(SHA),
                         .body = S("Two things."),
                         .event = HOST_REVIEW_REQUEST_CHANGES,
                         .comments = drafts,
                         .comment_count = 2};
    u64 id = 0;
    CHECK(hosting_submit_review(a, &f.client, 15, &review, &id, &error));
    CHECK_EQ(id, 7001);
    CHECK(asked(&f, "POST /repos/acme/widgets/pulls/15/reviews auth=yes {\"commit_id\":\"" SHA
                    "\",\"event\":\"REQUEST_CHANGES\",\"body\":\"Two things.\",\"comments\":["
                    "{\"path\":\"tests/test_collab.c\",\"line\":214,\"side\":\"RIGHT\","
                    "\"body\":\"This now fails.\"},{\"path\":\"src/collab/net.c\",\"line\":44,"
                    "\"side\":\"LEFT\",\"start_line\":40,\"start_side\":\"LEFT\","
                    "\"body\":\"And these?\"}]}"));

    HostComment reply;
    CHECK(
        hosting_reply(a, &f.client, 15, 503, S(""), S("Yes, after the timeout."), &reply, &error));
    CHECK_EQ(reply.id, 603);
    CHECK_EQ(reply.in_reply_to, 503);
    CHECK_STR(reply.body, S("Yes, after the timeout."));
    CHECK_STR(reply.author, S("ada"));
    CHECK_STR(reply.path, S("src/collab/session.c"));
    CHECK(asked(&f, "POST /repos/acme/widgets/pulls/15/comments/503/replies auth=yes "
                    "{\"body\":\"Yes, after the timeout.\"}"));

    // What was posted is there to read.
    HostThread *t;
    u32 count;
    CHECK(hosting_fetch_threads(a, &f.client, 15, &t, &count, &error));
    CHECK_EQ(count, 5);
    CHECK_EQ(t[1].count, 3);
    CHECK_EQ(t[1].comments[2]->id, 603);
    CHECK_EQ(t[3].comments[0]->id, 601);
    CHECK_EQ(t[3].comments[0]->line, 214);
    CHECK_STR(t[3].node_id, S("PRRT_new601"));
    CHECK_EQ(t[4].comments[0]->start_line, 40);
    CHECK_EQ(t[4].comments[0]->side, HOST_SIDE_LEFT);

    CHECK(!hosting_reply(a, &f.client, 15, 4242, S(""), S("x"), &reply, &error));
    CHECK_STR(error, S("404: Not Found"));
    CHECK_EQ(reply.id, 0);
    error = S("");
    CHECK(!hosting_reply(a, &f.client, 15, 503, S(""), S(""), &reply, &error));
    CHECK(str_starts_with(error, S("the request cannot be made")));

    // What the service refuses comes back in its words; what cannot be asked is not sent.
    HostReview approve = {.commit_id = S("a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1"),
                          .event = HOST_REVIEW_APPROVE};
    id = 5;
    CHECK(!hosting_submit_review(a, &f.client, 12, &approve, &id, &error));
    CHECK_STR(error, S("422: Can not approve your own pull request"));
    CHECK_EQ(id, 0);
    Str before = fake_asked(&f);
    HostReview empty = {.commit_id = S(SHA), .event = HOST_REVIEW_COMMENT};
    CHECK(!hosting_submit_review(a, &f.client, 15, &empty, &id, &error));
    CHECK_STR(error, S("the review says nothing"));
    CHECK_EQ(fake_asked(&f).len, before.len);
    approve.commit_id = S(SHA);
    CHECK(hosting_submit_review(a, &f.client, 15, &approve, &id, &error));
    CHECK_EQ(id, 7002);
    fake_stop(&f);
}

TEST(hosting_failures_are_told_without_the_token) {
    Fake f = fake_start();
    Arena *a = f.arena;
    Str login, error = S("");
    HostPull *pulls;
    u32 count;

    HostClient c = f.client;
    c.token = S("");
    CHECK(!hosting_fetch_user(a, &c, &login, &error));
    CHECK_STR(error, S("401: Requires authentication"));
    CHECK(asked(&f, "GET /user auth=no "));
    c.token = S("expired");
    CHECK(!hosting_fetch_user(a, &c, &login, &error));
    CHECK_STR(error, S("401: Bad credentials"));
    CHECK_EQ(login.len, 0);

    // A token that would add a header of its own is not sent.
    Str before = fake_asked(&f);
    c.token = S("two words");
    CHECK(!hosting_fetch_user(a, &c, &login, &error));
    CHECK_STR(error, S("the token is not one"));
    CHECK_EQ(fake_asked(&f).len, before.len);

    c = f.client;
    c.repo = S("broken");
    CHECK(!hosting_fetch_pulls(a, &c, &pulls, &count, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    CHECK(pulls == NULL);
    CHECK_EQ(count, 0);
    c.repo = S("scalar");
    CHECK(!hosting_fetch_pulls(a, &c, &pulls, &count, &error));
    CHECK_STR(error, S("the answer is not what was asked for"));
    c.repo = S("nothing");
    CHECK(!hosting_fetch_pulls(a, &c, &pulls, &count, &error));
    CHECK_STR(error, S("404: Not Found"));

    // The service repeating the token does not put it in front of the person.
    c.repo = S("echo");
    CHECK(!hosting_fetch_pulls(a, &c, &pulls, &count, &error));
    CHECK_STR(error, S("403: (message withheld)"));

    c.repo = S("slow");
    c.timeout_ms = 150;
    u64 start = os_now_ns();
    CHECK(!hosting_fetch_pulls(a, &c, &pulls, &count, &error));
    CHECK_STR(error, S("the service did not answer in time"));
    CHECK(os_now_ns() - start < 2500000000ull);

    // Over plain http the token goes nowhere but to this machine; nothing is sent.
    c = f.client;
    c.api_base = S("http://api.example.com");
    start = os_now_ns();
    CHECK(!hosting_fetch_user(a, &c, &login, &error));
    CHECK_STR(error, S("the token is only sent over https, to the service's API"));
    CHECK(os_now_ns() - start < 1000000000ull);
    HostRequest req = {.method = "GET", .url = S("http://api.example.com/user")};
    HostResponse res;
    CHECK(!hosting_send(a, &c, &req, &res, &error));
    CHECK_EQ(res.status, 0);
    // A NULL error is allowed.
    CHECK(!hosting_send(a, &c, &req, &res, NULL));

    // Nobody listening.
    c.api_base = S("http://127.0.0.1:1");
    error = S("");
    CHECK(!hosting_fetch_user(a, &c, &login, &error));
    CHECK(error.len > 0);
    CHECK(str_find(error, S(TOKEN)) == STR_NPOS);
    fake_stop(&f);
}

TEST(hosting_notes_request_and_answer) {
    Arena *a = arena_new(0);
    HostClient c = client();
    HostRequest r;
    CHECK(github_req_notes(a, &c, 15, 2, &r));
    CHECK(!strcmp(r.method, "GET"));
    CHECK_STR(r.url, S(BASE "issues/15/comments?per_page=100&page=2"));
    CHECK(github_req_notes(a, &c, 15, 0, &r));
    CHECK_STR(r.url, S(BASE "issues/15/comments?per_page=100&page=1"));
    CHECK(!github_req_notes(a, &c, 0, 1, &r));

    HostNote *n;
    u32 count;
    Str error = S("");
    CHECK(github_parse_notes(
        a,
        S("[{\"id\":801,\"body\":\"Can this\\nwait?\",\"user\":{\"login\":\"linus\"},"
          "\"created_at\":\"2026-12-10T13:00:00Z\",\"html_url\":\"https://example.com/n/801\"},"
          "{\"body\":\"no id\"},7,"
          "{\"id\":802,\"html_url\":\"javascript:alert(1)\",\"user\":null}]"),
        &n, &count, &error));
    CHECK_EQ(count, 2);
    CHECK_EQ(n[0].id, 801);
    CHECK_STR(n[0].body, S("Can this\nwait?"));
    CHECK_STR(n[0].author, S("linus"));
    CHECK_EQ(n[0].created, 1796907600);
    CHECK_STR(n[0].url, S("https://example.com/n/801"));
    // What is missing is empty, and a link that is no web address is not kept.
    CHECK_EQ(n[1].id, 802);
    CHECK_STR(n[1].body, S(""));
    CHECK_STR(n[1].author, S(""));
    CHECK_EQ(n[1].created, 0);
    CHECK_STR(n[1].url, S(""));
    CHECK(github_parse_notes(a, S("[]"), &n, &count, &error));
    CHECK_EQ(count, 0);
    CHECK(!github_parse_notes(a, S("{\"id\":1}"), &n, &count, &error));
    CHECK_EQ(count, 0);
    CHECK(error.len > 0);

    HostNote one;
    CHECK(github_parse_note(a, S("{\"id\":901,\"body\":\"x\"}"), &one, &error));
    CHECK_EQ(one.id, 901);
    CHECK_STR(one.body, S("x"));
    error = S("");
    CHECK(!github_parse_note(a, S("{\"body\":\"x\"}"), &one, &error));
    CHECK_EQ(one.id, 0);
    CHECK_STR(one.body, S(""));
    CHECK_STR(error, S("the answer is not a comment"));
    CHECK(!github_parse_note(a, S("[1]"), &one, &error));
    arena_free(a);
}

TEST(hosting_note_request_holds_the_text) {
    Arena *a = arena_new(0);
    HostClient c = client();
    HostRequest r;
    CHECK(github_req_note(a, &c, 15, S("A \"word\".\n"), &r));
    CHECK(!strcmp(r.method, "POST"));
    CHECK_STR(r.url, S(BASE "issues/15/comments"));
    CHECK_STR(r.body, S("{\"body\":\"A \\\"word\\\".\\n\"}"));
    CHECK(!github_req_note(a, &c, 0, S("x"), &r));
    CHECK(!github_req_note(a, &c, 15, S(""), &r));
    // As long as a body may be, and one byte more.
    char *big = arena_alloc_n(a, char, HOST_MAX_TEXT + 1);
    memset(big, 'a', HOST_MAX_TEXT + 1);
    CHECK(github_req_note(a, &c, 15, (Str){big, HOST_MAX_TEXT}, &r));
    CHECK(!github_req_note(a, &c, 15, (Str){big, HOST_MAX_TEXT + 1}, &r));
    CHECK_STR(r.url, S(""));
    // A client that names no repository cannot be asked.
    HostClient nowhere = c;
    nowhere.repo = S("");
    CHECK(!github_req_note(a, &nowhere, 15, S("x"), &r));
    CHECK(!github_req_notes(a, &nowhere, 15, 1, &r));
    arena_free(a);
}

TEST(hosting_fetch_notes_and_post_one) {
    Fake f = fake_start();
    Arena *a = f.arena;
    Str error = S("");
    HostNote *n;
    u32 count;
    CHECK(hosting_fetch_notes(a, &f.client, 15, &n, &count, &error));
    CHECK_EQ(count, 1);
    CHECK_EQ(n[0].id, 801);
    CHECK_STR(n[0].author, S("linus"));
    CHECK_STR(n[0].body, S("Can this wait for the release?"));
    HostNote made;
    CHECK(hosting_post_note(a, &f.client, 15, S("It cannot."), &made, &error));
    CHECK_EQ(made.id, 901);
    CHECK_STR(made.author, S("ada"));
    CHECK_STR(made.body, S("It cannot."));
    CHECK(asked(&f, "POST /repos/acme/widgets/issues/15/comments auth=yes {\"body\":\"It "
                    "cannot.\"}"));
    // A page at a time: every one is asked for.
    f.client.page = 1;
    CHECK(hosting_fetch_notes(a, &f.client, 15, &n, &count, &error));
    CHECK_EQ(count, 2);
    CHECK_EQ(n[1].id, 901);
    f.client.page = 0;
    CHECK(hosting_fetch_notes(a, &f.client, 12, &n, &count, &error));
    CHECK_EQ(count, 0);
    error = S("");
    CHECK(!hosting_fetch_notes(a, &f.client, 99, &n, &count, &error));
    CHECK(error.len > 0);
    count = 7;
    CHECK(!hosting_fetch_notes(a, &f.client, 0, &n, &count, &error));
    CHECK_EQ(count, 0);
    error = S("");
    CHECK(!hosting_post_note(a, &f.client, 15, S(""), &made, &error));
    CHECK_EQ(made.id, 0);
    CHECK(error.len > 0);
    fake_stop(&f);
}
