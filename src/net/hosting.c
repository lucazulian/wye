// What the services behind net/hosting.h share: the remote, the token, the text of answers,
// logs and their references, threads, the exchanges; and the verbs, each sent to the client's
// service (hosting_github.c, hosting_gitlab.c, hosting_bitbucket.c).
#include "net/hosting.h"

#include "base/array.h"
#include "base/json.h"
#include "net/hosting_wire.h"
#include "net/http.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ERROR_TEXT 200
#define MAX_REF_PATH 512
#define MAX_REF_DIGITS 7
#define MAX_ID 9007199254740992.0 // integers a JSON number holds exactly
#define MAX_LINE 100000000.0
#define CLI_TIMEOUT_MS 5000
#define MAX_OWNER 255

bool host_fail(Arena *arena, Str *error, const char *fmt, ...) {
    if (!error) return false;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    *error = str_dup(arena, str_from_cstr(buf));
    return false;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_alnum(char c) {
    return is_digit(c) || is_alpha(c);
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

bool host_eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++)
        if (lower(a.ptr[i]) != lower(b.ptr[i])) return false;
    return true;
}

// --- the services -----------------------------------------------------------------

typedef struct ServiceRow {
    HostService service;
    const char *host;    // of the public service
    const char *api;     // its API there
    const char *own_api; // the API of an installation of one's own, after "https://HOST"; NULL:
                         // there is none
    const char *env[2];  // variables a token is read from, in order
    const HostVerbs *verbs;
} ServiceRow;

static const ServiceRow k_services[HOST_PROVIDER_COUNT] = {
    [HOST_GITHUB] = {{"GitHub", "pull request", "gh", "GH_TOKEN or GITHUB_TOKEN", true, true},
                     "github.com",
                     "https://api.github.com",
                     "/api/v3",
                     {"GH_TOKEN", "GITHUB_TOKEN"},
                     &k_github_verbs},
    [HOST_GITLAB] = {{"GitLab", "merge request", "glab", "GITLAB_TOKEN", false, true},
                     "gitlab.com",
                     "https://gitlab.com/api/v4",
                     "/api/v4",
                     {"GITLAB_TOKEN", NULL},
                     &k_gitlab_verbs},
    [HOST_BITBUCKET] = {{"Bitbucket", "pull request", NULL, "BITBUCKET_TOKEN", false, false},
                        "bitbucket.org",
                        "https://api.bitbucket.org/2.0",
                        NULL,
                        {"BITBUCKET_TOKEN", NULL},
                        &k_bitbucket_verbs},
};

static const ServiceRow *row(HostProvider p) {
    return &k_services[(u32)p < HOST_PROVIDER_COUNT ? p : HOST_GITHUB];
}

const HostService *hosting_service(HostProvider provider) {
    return &row(provider)->service;
}

HostProvider hosting_provider(Str host, HostProvider other) {
    for (u32 p = 0; p < HOST_PROVIDER_COUNT; p++)
        if (host_eq_nocase(host, str_from_cstr(k_services[p].host))) return (HostProvider)p;
    return other;
}

// --- the remote -----------------------------------------------------------------

bool host_name_ok(Str s) {
    if (!s.len || s.len > 100 || str_eq(s, S(".")) || str_eq(s, S(".."))) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!is_alnum(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return true;
}

// An owner of GitLab, whose groups nest: names between single slashes.
static bool groups_ok(Str s) {
    if (s.len > MAX_OWNER) return false;
    u32 parts = 0;
    for (usize at = 0; at <= s.len; parts++) {
        usize slash = str_find_char(str_sub(s, at, s.len), '/');
        usize end = slash == STR_NPOS ? s.len : at + slash;
        if (!host_name_ok(str_sub(s, at, end))) return false;
        at = end + 1;
    }
    return parts <= HOST_MAX_GROUPS;
}

static bool host_ok(Str s) {
    if (!s.len || s.len > 253) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        bool edge = i == 0 || i + 1 == s.len;
        if (is_alnum(c)) continue;
        if (c != '.' && c != '-') return false;
        if (edge || (c == '.' && s.ptr[i - 1] == '.')) return false;
    }
    return true;
}

static bool port_ok(Str s) {
    if (!s.len || s.len > 5) return false;
    u32 n = 0;
    for (usize i = 0; i < s.len; i++) {
        if (!is_digit(s.ptr[i])) return false;
        n = n * 10 + (u32)(s.ptr[i] - '0');
    }
    return n >= 1 && n <= 65535;
}

// "[user@]host[:port]"; the port only where the form has one.
static bool authority_parse(Str s, bool with_port, Str *host) {
    usize at = str_find_char(s, '@');
    if (at != STR_NPOS) {
        if (!host_name_ok(str_sub(s, 0, at))) return false;
        s = str_sub(s, at + 1, s.len);
    }
    usize colon = str_find_char(s, ':');
    if (colon != STR_NPOS) {
        if (!with_port || !port_ok(str_sub(s, colon + 1, s.len))) return false;
        s = str_sub(s, 0, colon);
    }
    *host = s;
    return host_ok(s);
}

bool hosting_remote_parse(Arena *arena, Str url, HostRemote *out) {
    *out = (HostRemote){0};
    Str s = str_trim(url);
    if (s.len > 2048) return false;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        if (c <= ' ' || c >= 0x7f || c == '?' || c == '#' || c == '\\' || c == '%') return false;
    }
    Str authority, path, host;
    bool with_port = true;
    usize skip = str_starts_with(s, S("https://"))  ? 8
                 : str_starts_with(s, S("http://")) ? 7
                 : str_starts_with(s, S("ssh://"))  ? 6
                                                    : 0;
    if (skip) {
        Str rest = str_sub(s, skip, s.len);
        usize slash = str_find_char(rest, '/');
        if (slash == STR_NPOS) return false;
        authority = str_sub(rest, 0, slash);
        path = str_sub(rest, slash + 1, rest.len);
    } else {
        // user@host:owner/repo, as scp writes it. A "//" would be a scheme not understood.
        usize colon = str_find_char(s, ':');
        if (colon == STR_NPOS || str_find(s, S("//")) != STR_NPOS) return false;
        authority = str_sub(s, 0, colon);
        path = str_sub(s, colon + 1, s.len);
        with_port = false;
    }
    if (!authority_parse(authority, with_port, &host)) return false;
    if (str_ends_with(path, S("/"))) path = str_sub(path, 0, path.len - 1);
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    if (!slash) return false;
    Str owner = str_sub(path, 0, slash - 1), repo = str_sub(path, slash, path.len);
    if (str_ends_with(repo, S(".git"))) repo = str_sub(repo, 0, repo.len - 4);
    HostProvider provider = hosting_provider(host, HOST_GITHUB);
    // GitLab nests groups, on its own host and on one of one's own; GitHub's and Bitbucket's
    // own hosts have one owner, so a third part there is a page, not a repository.
    bool nests =
        provider == HOST_GITLAB || !host_eq_nocase(host, str_from_cstr(row(provider)->host));
    if (!(nests ? groups_ok(owner) : host_name_ok(owner)) || !host_name_ok(repo)) return false;
    char *h = str_cstr(arena, host);
    for (usize i = 0; i < host.len; i++) h[i] = lower(h[i]);
    out->host = (Str){h, host.len};
    out->owner = str_dup(arena, owner);
    out->repo = str_dup(arena, repo);
    out->provider = provider;
    return true;
}

Str hosting_remote_url(Arena *arena, const HostRemote *r, HostRemoteForm form) {
    const char *fmt = form == HOST_REMOTE_SCP   ? "git@%.*s:%.*s/%.*s.git"
                      : form == HOST_REMOTE_SSH ? "ssh://git@%.*s/%.*s/%.*s.git"
                                                : "https://%.*s/%.*s/%.*s.git";
    return str_fmt(arena, fmt, STR_ARG(r->host), STR_ARG(r->owner), STR_ARG(r->repo));
}

Str host_escape(Arena *arena, Str s, bool keep_slash) {
    char *out = arena_push(arena, s.len * 3 + 1, 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '.' || c == '_' || c == '~' || (keep_slash && c == '/');
        if (plain) {
            out[n++] = (char)c;
        } else {
            static const char hex[] = "0123456789ABCDEF";
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    return (Str){out, n};
}

Str hosting_compare_url(Arena *arena, const HostRemote *remote, Str base, Str branch) {
    Str into = host_escape(arena, base, true), from = host_escape(arena, branch, true);
    const char *fmt =
        remote->provider == HOST_GITLAB
            ? "https://%.*s/%.*s/%.*s/-/merge_requests/new?merge_request%%5Btarget_branch%%5D="
              "%.*s&merge_request%%5Bsource_branch%%5D=%.*s"
        : remote->provider == HOST_BITBUCKET
            ? "https://%.*s/%.*s/%.*s/pull-requests/new?dest=%.*s&source=%.*s"
            : "https://%.*s/%.*s/%.*s/compare/%.*s...%.*s?expand=1";
    return str_fmt(arena, fmt, STR_ARG(remote->host), STR_ARG(remote->owner), STR_ARG(remote->repo),
                   STR_ARG(into), STR_ARG(from));
}

Str hosting_api_base(Arena *arena, HostProvider provider, Str host) {
    const ServiceRow *r = row(provider);
    if (host_eq_nocase(host, str_from_cstr(r->host))) return str_from_cstr(r->api);
    if (!r->own_api) return S("");
    return str_fmt(arena, "https://%.*s%s", STR_ARG(host), r->own_api);
}

// --- the token --------------------------------------------------------------------

static bool token_ok(Str t) {
    if (!t.len || t.len > HOST_MAX_TOKEN) return false;
    for (usize i = 0; i < t.len; i++)
        if (t.ptr[i] <= ' ' || t.ptr[i] >= 0x7f) return false;
    return true;
}

static const char *real_env(void *user, const char *name) {
    UNUSED(user);
    return getenv(name);
}

// What the program printed of the token: all of it for gh, the word after "Token: " in what
// glab tells of its sign-in.
static Str cli_token(HostProvider provider, Str out, Str err) {
    if (provider != HOST_GITLAB) return str_trim(out);
    for (u32 k = 0; k < 2; k++) {
        Str text = k ? err : out;
        usize at = str_find(text, S("Token: "));
        if (at == STR_NPOS) continue;
        Str rest = str_sub(text, at + 7, text.len);
        usize end = 0;
        while (end < rest.len && (u8)rest.ptr[end] > ' ') end++;
        return str_sub(rest, 0, end);
    }
    return S("");
}

bool hosting_token(Arena *arena, const HostTokenSource *src, Str *token, Str *error) {
    *token = S("");
    const ServiceRow *r = row(src->provider);
    for (usize i = 0; i < ARRAY_LEN(r->env) && r->env[i]; i++) {
        const char *v = src->env ? src->env(src->user, r->env[i]) : real_env(NULL, r->env[i]);
        Str t = str_trim(str_from_cstr(v ? v : ""));
        if (!t.len) continue;
        if (!token_ok(t)) return host_fail(arena, error, "%s does not hold a token", r->env[i]);
        *token = str_dup(arena, t);
        return true;
    }
    const char *cli = src->cli ? src->cli : r->service.cli;
    if (!src->use_cli || !cli)
        return host_fail(arena, error, "no token: set %s in the environment", r->service.env);
    ArenaMark scratch = scratch_begin(arena);
    bool gitlab = src->provider == HOST_GITLAB;
    char *argv[7] = {(char *)cli, "auth", gitlab ? "status" : "token", NULL, NULL, NULL, NULL};
    u32 n = 3;
    if (gitlab) argv[n++] = "--show-token";
    if (src->host.len && host_ok(src->host) && !host_eq_nocase(src->host, str_from_cstr(r->host))) {
        argv[n++] = "--hostname";
        argv[n++] = str_cstr(scratch.arena, src->host);
    }
    char out[HOST_MAX_TOKEN + 64], err[HOST_MAX_TOKEN + 1024];
    usize len = 0;
    int code = process_capture(argv, out, sizeof out, &len, err, sizeof err, CLI_TIMEOUT_MS);
    Str t = cli_token(src->provider, (Str){out, len}, str_from_cstr(err));
    bool ok = code == 0 && token_ok(t);
    if (ok) *token = str_dup(arena, t);
    // The program's answer is a secret: it stays nowhere but in the caller's arena.
    memset(out, 0, sizeof out);
    memset(err, 0, sizeof err);
    scratch_end(scratch);
    if (!ok)
        return host_fail(arena, error, "no token: set %s, or sign in with `%s auth login`",
                         r->service.env, r->service.cli ? r->service.cli : cli);
    return true;
}

// https, or plain http to this machine alone.
static bool secure_url(Str url) {
    HttpUrl u;
    if (!http_parse_url(url, &u)) return false;
    if (u.https) return true;
    Str host = str_from_cstr(u.host);
    return str_eq(host, S("127.0.0.1")) || host_eq_nocase(host, S("localhost"));
}

bool hosting_token_allowed(Str url, Str api_base) {
    HttpUrl u, api;
    if (!secure_url(url) || !http_parse_url(url, &u) || !http_parse_url(api_base, &api))
        return false;
    return u.https == api.https && u.port == api.port &&
           host_eq_nocase(str_from_cstr(u.host), str_from_cstr(api.host));
}

// --- text from the other side -----------------------------------------------------

// A copy of at most max bytes, cut between two characters.
Str host_bounded(Arena *arena, Str s, usize max) {
    if (s.len > max) {
        usize cut = max;
        while (cut > 0 && ((u8)s.ptr[cut] & 0xc0) == 0x80) cut--;
        s.len = cut;
    }
    return str_dup(arena, s);
}

// A text field: a body, kept as it is.
Str host_text_field(Arena *arena, const JsonValue *v, const char *key) {
    return host_bounded(arena, json_str(json_get(v, key), S("")), HOST_MAX_TEXT);
}

// A one-line field: a title, a login, a path, a ref. Control characters become spaces.
Str host_name_of(Arena *arena, const JsonValue *v) {
    Str s = host_bounded(arena, json_str(v, S("")), HOST_MAX_NAME);
    char *p = (char *)s.ptr;
    for (usize i = 0; i < s.len; i++)
        if ((u8)p[i] < ' ' || p[i] == 0x7f) p[i] = ' ';
    return s;
}

Str host_name_field(Arena *arena, const JsonValue *v, const char *key) {
    return host_name_of(arena, json_get(v, key));
}

// A page for a browser: only http(s), without spaces, else empty.
Str host_url_field(Arena *arena, const JsonValue *v, const char *key) {
    Str s = json_str(json_get(v, key), S(""));
    if (s.len > HOST_MAX_NAME) return S("");
    if (!str_starts_with(s, S("https://")) && !str_starts_with(s, S("http://"))) return S("");
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] <= ' ' || s.ptr[i] == 0x7f) return S("");
    return str_dup(arena, s);
}

// A positive whole number no larger than max, else 0.
u64 host_whole(const JsonValue *v, f64 max) {
    if (!v || v->type != JSON_NUMBER) return 0;
    f64 n = v->number;
    if (!(n >= 1 && n <= max) || n != (f64)(u64)n) return 0;
    return (u64)n;
}

u64 host_id_field(const JsonValue *v, const char *key) {
    return host_whole(json_get(v, key), MAX_ID);
}

u32 host_line_field(const JsonValue *v, const char *key) {
    return (u32)host_whole(json_get(v, key), MAX_LINE);
}

static bool two_digits(Str s, usize at, u32 *out) {
    if (at + 2 > s.len || !is_digit(s.ptr[at]) || !is_digit(s.ptr[at + 1])) return false;
    *out = (u32)(s.ptr[at] - '0') * 10 + (u32)(s.ptr[at + 1] - '0');
    return true;
}

bool hosting_time_parse(Str s, i64 *out) {
    *out = 0;
    // "YYYY-MM-DDTHH:MM:SS", then perhaps a fraction, then "Z" or "+HH:MM".
    if (s.len < 20 || s.len > 40) return false;
    u32 century, years, month, day, hour, minute, second;
    if (!two_digits(s, 0, &century) || !two_digits(s, 2, &years) || s.ptr[4] != '-' ||
        !two_digits(s, 5, &month) || s.ptr[7] != '-' || !two_digits(s, 8, &day) ||
        s.ptr[10] != 'T' || !two_digits(s, 11, &hour) || s.ptr[13] != ':' ||
        !two_digits(s, 14, &minute) || s.ptr[16] != ':' || !two_digits(s, 17, &second))
        return false;
    u32 year = century * 100 + years;
    static const u8 k_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (year < 1970 || month < 1 || month > 12 || day < 1) return false;
    if (day > k_days[month - 1] + (u32)(leap && month == 2)) return false;
    if (hour > 23 || minute > 59 || second > 59) return false;
    usize at = 19;
    if (s.ptr[at] == '.') {
        at++;
        usize digits = 0;
        while (at < s.len && is_digit(s.ptr[at])) at++, digits++;
        if (!digits) return false;
    }
    i64 offset = 0;
    if (at + 1 == s.len && s.ptr[at] == 'Z') {
        offset = 0;
    } else if (at + 6 == s.len && (s.ptr[at] == '+' || s.ptr[at] == '-')) {
        u32 oh, om;
        if (!two_digits(s, at + 1, &oh) || s.ptr[at + 3] != ':' || !two_digits(s, at + 4, &om))
            return false;
        if (oh > 23 || om > 59) return false;
        offset = (i64)(oh * 3600 + om * 60);
        if (s.ptr[at] == '-') offset = -offset;
    } else {
        return false;
    }
    // Days since 1970 of a date of the Gregorian calendar, counting years from March.
    i64 y = (i64)year - (month <= 2);
    i64 era = y / 400;
    i64 yoe = y - era * 400;
    i64 doy = (153 * ((i64)month + (month > 2 ? -3 : 9)) + 2) / 5 + (i64)day - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + doe - 719468;
    *out = days * 86400 + (i64)(hour * 3600 + minute * 60 + second) - offset;
    return true;
}

i64 host_time_field(const JsonValue *v, const char *key) {
    i64 t;
    return hosting_time_parse(json_str(json_get(v, key), S("")), &t) && t > 0 ? t : 0;
}

JsonValue *host_parse_json(Arena *scratch, Arena *arena, Str json, JsonType type, Str *error) {
    if (json.len > HOST_MAX_RESPONSE) {
        host_fail(arena, error, "the answer is too large");
        return NULL;
    }
    JsonValue *v = json_parse(scratch, json, NULL);
    if (!v || v->type != type) {
        host_fail(arena, error, "the answer is not what was asked for");
        return NULL;
    }
    return v;
}

static void clean_line(char *p, usize len) {
    for (usize i = 0; i < len; i++)
        if ((u8)p[i] < ' ' || p[i] == 0x7f) p[i] = ' ';
}

// One bounded line out of a message of the other side, without the token.
Str host_message_text(Arena *arena, Str message, Str token) {
    Str m = host_bounded(arena, str_trim(message), MAX_ERROR_TEXT);
    clean_line((char *)m.ptr, m.len);
    // Looked for in the whole message: the bound may cut a token, and part of one is not shown
    // either.
    if (token.len && str_find(message, token) != STR_NPOS) return S("(message withheld)");
    return m;
}

Str hosting_error_message(Arena *arena, int status, Str body, Str token) {
    ArenaMark scratch = scratch_begin(arena);
    Str message = S("");
    if (body.len <= KB(64)) {
        const JsonValue *v = json_parse(scratch.arena, body, NULL);
        // GitHub and GitLab say {"message": ...}; GitLab's OAuth and Bitbucket {"error": ...},
        // Bitbucket with the message inside.
        Str said = json_str(json_get(v, "message"), S(""));
        if (!said.len) said = json_str(json_get(v, "error"), S(""));
        if (!said.len) said = json_str(json_path(v, "error.message"), S(""));
        message = host_message_text(arena, said, token);
    }
    scratch_end(scratch);
    if (message.len) return str_fmt(arena, "%d: %.*s", status, STR_ARG(message));
    return str_fmt(arena, "status %d", status);
}

// --- requests ---------------------------------------------------------------------------

bool host_client_ok(const HostClient *c, bool groups) {
    HttpUrl u;
    Str b = c->api_base;
    if (!b.len || b.len > HOST_MAX_NAME || str_ends_with(b, S("/"))) return false;
    if (str_find_char(b, '?') != STR_NPOS || str_find_char(b, '#') != STR_NPOS) return false;
    bool owner = groups ? groups_ok(c->owner) : host_name_ok(c->owner);
    return http_parse_url(b, &u) && owner && host_name_ok(c->repo);
}

u32 host_page_size(const HostClient *c, u32 max) {
    return c->page ? MIN(c->page, max) : max;
}

u64 host_job_number(Str job) {
    if (!job.len || job.len > 16) return 0;
    u64 n = 0;
    for (usize i = 0; i < job.len; i++) {
        if (!is_digit(job.ptr[i])) return 0;
        n = n * 10 + (u64)(job.ptr[i] - '0');
    }
    return n;
}

void *host_copy(Arena *arena, const void *items, usize n, usize size) {
    void *out = arena_push(arena, (n ? n : 1) * size, 8);
    if (n) memcpy(out, items, n * size);
    return out;
}

Str host_json_strings(Arena *arena, const char *const *keys, const Str *values, u32 count) {
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    for (u32 i = 0; i < count; i++) {
        json_key(&w, keys[i]);
        json_write_str(&w, values[i]);
    }
    json_end_object(&w);
    Str out = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return out;
}

HostPullKind hosting_pull_kind(const HostPull *pull, Str login) {
    if (!login.len) return HOST_PULL_OTHER;
    if (host_eq_nocase(pull->author, login)) return HOST_PULL_MINE;
    for (u32 i = 0; i < pull->reviewer_count; i++)
        if (host_eq_nocase(pull->reviewers[i], login)) return HOST_PULL_TO_REVIEW;
    return HOST_PULL_OTHER;
}

HostCheckState hosting_check_state(Str status, Str conclusion) {
    if (!str_eq(status, S("completed"))) return HOST_CHECK_PENDING;
    if (str_eq(conclusion, S("success"))) return HOST_CHECK_PASSED;
    if (str_eq(conclusion, S("neutral")) || str_eq(conclusion, S("skipped")) ||
        str_eq(conclusion, S("stale")))
        return HOST_CHECK_SKIPPED;
    return HOST_CHECK_FAILED;
}

HostCheckSummary hosting_check_summary(const HostCheck *checks, u32 count) {
    HostCheckSummary s = {0};
    for (u32 i = 0; i < count; i++) {
        switch (checks[i].state) {
        case HOST_CHECK_PASSED:
            s.passed++;
            break;
        case HOST_CHECK_FAILED:
            s.failed++;
            break;
        case HOST_CHECK_PENDING:
            s.pending++;
            break;
        case HOST_CHECK_SKIPPED:
            s.skipped++;
            break;
        }
    }
    return s;
}

Str hosting_check_summary_text(Arena *arena, HostCheckSummary s) {
    const struct {
        u32 n;
        const char *word;
    } parts[] = {
        {s.passed, "passed"}, {s.failed, "failed"}, {s.pending, "pending"}, {s.skipped, "skipped"}};
    Str text = S("");
    for (usize i = 0; i < ARRAY_LEN(parts); i++) {
        if (!parts[i].n) continue;
        text = str_fmt(arena, "%.*s%s%u %s", STR_ARG(text), text.len ? ", " : "", parts[i].n,
                       parts[i].word);
    }
    return text.len ? text : S("no checks");
}

bool host_sha_ok(Str sha) {
    if (sha.len < 7 || sha.len > 64) return false;
    for (usize i = 0; i < sha.len; i++) {
        char c = lower(sha.ptr[i]);
        if (!is_digit(c) && !(c >= 'a' && c <= 'f')) return false;
    }
    return true;
}

// --- references to files in a log --------------------------------------------------------

static bool path_char(char c) {
    return is_alnum(c) || c == '_' || c == '.' || c == '/' || c == '-' || c == '+' || c == '@' ||
           c == '~';
}

// Whether a run of path characters before ":N" is a file's path rather than a time, a version
// or a host.
static bool ref_path_ok(Str p) {
    if (!p.len || p.len > MAX_REF_PATH) return false;
    char first = p.ptr[0], last = p.ptr[p.len - 1];
    if (first == '-' || first == '+' || last == '/' || last == '.') return false;
    if (str_find(p, S("//")) != STR_NPOS) return false;
    bool letter = false, slash = false, at = false;
    usize dot = STR_NPOS;
    for (usize i = 0; i < p.len; i++) {
        char c = p.ptr[i];
        letter |= is_alpha(c);
        at |= c == '@';
        if (c == '/') slash = true, dot = STR_NPOS;
        if (c == '.') dot = i;
    }
    if (!letter) return false;
    if (slash) return true;
    // A bare name: it needs an extension that starts with a letter, as "main.c" and unlike
    // "1.2.3", "localhost" and "git@host.org".
    if (at || dot == STR_NPOS || !is_alpha(p.ptr[dot + 1])) return false;
    for (usize i = dot + 1; i < p.len; i++)
        if (!is_alnum(p.ptr[i])) return false;
    return true;
}

// The digits at `at`, as a number from 1; 0 when there are none, too many, or the number is 0.
static u32 ref_number(Str text, usize at, usize *end) {
    u32 n = 0;
    usize i = at;
    while (i < text.len && is_digit(text.ptr[i]) && i - at <= MAX_REF_DIGITS)
        n = n * 10 + (u32)(text.ptr[i++] - '0');
    *end = i;
    return i - at > MAX_REF_DIGITS ? 0 : n;
}

// What may not follow the last number: more of a word, of a path, of a time or of a version.
static bool ref_ends(Str text, usize at) {
    if (at >= text.len) return true;
    char c = text.ptr[at], after = at + 1 < text.len ? text.ptr[at + 1] : ' ';
    if (is_alnum(c) || c == '_' || c == '/') return false;
    if (c == '.' && is_alnum(after)) return false;
    if (c == ':' && is_digit(after)) return false;
    return true;
}

// "2026-01-31T12:00:00.1234567Z " at the start of a line: how many bytes, or 0.
static usize log_stamp(Str line) {
    static const char k_shape[] = "dddd-dd-ddTdd:dd:dd";
    usize n = sizeof k_shape - 1;
    if (line.len < n + 1) return 0; // mutate: ignore (n alone fails below as well)
    for (usize i = 0; i < n; i++)
        if (k_shape[i] == 'd' ? !is_digit(line.ptr[i]) : line.ptr[i] != k_shape[i]) return 0;
    if (line.ptr[n] == '.') { // there is a byte after the shape: the length was checked
        n++;
        while (n < line.len && is_digit(line.ptr[n])) n++;
    }
    if (n >= line.len || line.ptr[n] != 'Z') return 0;
    n++;
    if (n < line.len && line.ptr[n] == ' ') n++;
    return n;
}

// An escape sequence at line[at], which is ESC: how many bytes it takes. The line holds no
// line break, so a sequence never runs past it.
static usize log_escape(Str line, usize at) {
    usize i = at + 1;
    if (i >= line.len) return 1;
    char c = line.ptr[i];
    if (c == '[') { // CSI: parameters, then one final byte
        i++;
        while (i < line.len && (u8)line.ptr[i] >= 0x20 && (u8)line.ptr[i] < 0x40) i++;
        if (i < line.len) {
            u8 final = (u8)line.ptr[i];
            // 0x3f is taken above, and a 0x7f left here is dropped as a control character.
            if (final >= 0x40 && final < 0x7f) i++; // mutate: ignore
        }
        return i - at;
    }
    if (c == ']') { // OSC: up to BEL or ESC, which the caller drops as it drops any other
        for (i++; i < line.len && line.ptr[i] != 0x07 && line.ptr[i] != 0x1b; i++) {
        }
        return i - at;
    }
    return 2;
}

Str hosting_log_clean(Arena *arena, Str log) {
    char *out = arena_alloc_n(arena, char, log.len + 1); // mutate: ignore (only room)
    usize len = 0, at = 0;
    while (at < log.len) { // mutate: ignore (at == len is an empty last line, which adds nothing)
        usize end = str_find_char(str_sub(log, at, log.len), '\n');
        end = end == STR_NPOS ? log.len : at + end;
        Str line = str_sub(log, at, end);
        line = str_sub(line, log_stamp(line), line.len);
        bool drop = str_starts_with(line, S("##[endgroup]"));
        if (str_starts_with(line, S("##[group]"))) line = str_sub(line, 9, line.len);
        // An annotation's marker becomes a word, which is all it says.
        static const struct {
            Str marker, word;
        } k_marks[] = {{S("##[error]"), S("Error: ")},
                       {S("##[warning]"), S("Warning: ")},
                       {S("##[notice]"), S("Notice: ")}};
        for (usize m = 0; !drop && m < ARRAY_LEN(k_marks); m++) {
            if (!str_starts_with(line, k_marks[m].marker)) continue;
            line = str_sub(line, k_marks[m].marker.len, line.len);
            memcpy(out + len, k_marks[m].word.ptr, k_marks[m].word.len);
            len += k_marks[m].word.len;
        }
        for (usize i = 0; !drop && i < line.len;) {
            u8 c = (u8)line.ptr[i];
            Str rest = str_sub(line, i, line.len);
            if (c == 0x1b) {
                i += log_escape(line, i);
            } else if (str_starts_with(rest, S("section_start:")) ||
                       str_starts_with(rest, S("section_end:"))) {
                // GitLab's marker of a collapsible section runs to a carriage return.
                usize cr = str_find_char(rest, '\r');
                i = cr == STR_NPOS ? line.len : i + cr + 1;
            } else {
                if (c >= 0x20 ? c != 0x7f : c == '\t') out[len++] = (char)c;
                i++;
            }
        }
        if (!drop && end < log.len) out[len++] = '\n';
        at = end + 1;
    }
    return (Str){out, len};
}

u32 hosting_log_refs(Arena *arena, Str text, HostLogRef **out) {
    Array(HostLogRef) refs = {0};
    usize i = 0;
    while (i < text.len && refs.len < HOST_MAX_LOG_REFS) {
        if (!path_char(text.ptr[i])) {
            i++;
            continue;
        }
        usize start = i;
        while (i < text.len && path_char(text.ptr[i])) i++;
        // After a ":" comes the rest of a URL or of a time, not a path of its own.
        if (start > 0 && text.ptr[start - 1] == ':') continue;
        if (i >= text.len || text.ptr[i] != ':') continue;
        Str path = str_sub(text, start, i);
        usize end, col_end;
        u32 line = ref_number(text, i + 1, &end), col = 0;
        if (!line || !ref_path_ok(path)) continue;
        if (end < text.len && text.ptr[end] == ':') {
            col = ref_number(text, end + 1, &col_end);
            if (col) end = col_end;
        }
        if (!ref_ends(text, end)) continue;
        while (str_starts_with(path, S("./"))) path = str_sub(path, 2, path.len);
        if (!path.len) continue;
        HostLogRef ref = {.start = start, .end = end, .path = path, .line = line, .col = col};
        array_push(&refs, ref);
        i = end;
    }
    u32 count = (u32)refs.len;
    *out = arena_alloc_n(arena, HostLogRef, count ? count : 1);
    if (count) memcpy(*out, refs.items, count * sizeof **out);
    array_free(&refs);
    return count;
}

u32 hosting_threads(Arena *arena, HostComment *comments, u32 count, HostThread **out) {
    ArenaMark scratch = scratch_begin(arena);
    // The thread of each comment: that of the comment it answers, when that one came before
    // it, so that no chain of replies can go round.
    u32 *thread_of = arena_alloc_n(scratch.arena, u32, count ? count : 1);
    u32 *sizes = arena_alloc_n(scratch.arena, u32, count ? count : 1);
    u32 threads = 0;
    for (u32 i = 0; i < count; i++) {
        u32 parent = i;
        for (u32 k = 0; k < i && comments[i].in_reply_to; k++) {
            if (comments[k].id != comments[i].in_reply_to) continue;
            parent = k;
            break;
        }
        thread_of[i] = parent < i ? thread_of[parent] : threads++;
        sizes[thread_of[i]]++;
    }
    *out = arena_alloc_n(arena, HostThread, threads ? threads : 1);
    for (u32 t = 0; t < threads; t++)
        (*out)[t].comments = arena_alloc_n(arena, HostComment *, sizes[t]);
    for (u32 i = 0; i < count; i++) {
        HostThread *t = &(*out)[thread_of[i]];
        t->comments[t->count++] = &comments[i];
    }
    scratch_end(scratch);
    return threads;
}

void hosting_threads_apply(HostThread *threads, u32 count, const HostThreadState *states,
                           u32 state_count) {
    for (u32 t = 0; t < count; t++) {
        if (!threads[t].count) continue;
        for (u32 s = 0; s < state_count; s++) {
            if (states[s].first_comment != threads[t].comments[0]->id) continue;
            threads[t].node_id = states[s].node_id;
            threads[t].resolved = states[s].resolved;
            break;
        }
    }
}

// --- the exchanges -------------------------------------------------------------------------

typedef struct Sink {
    ByteBuf buf;
    usize limit;
    bool tail;    // keep the end of what is over the limit, not fail
    bool dropped; // the beginning went
    bool over;
} Sink;

static void sink_body(void *user, Str bytes) {
    Sink *s = user;
    if (s->over) return;
    if (!s->tail && s->buf.len + bytes.len > s->limit) {
        s->over = true;
        return;
    }
    array_append(&s->buf, (const u8 *)bytes.ptr, bytes.len);
    if (s->buf.len > 2 * s->limit) {
        memmove(s->buf.items, s->buf.items + s->buf.len - s->limit, s->limit);
        s->buf.len = s->limit;
        s->dropped = true;
    }
}

// What is kept of a text over its bound: the last `limit` bytes, from the start of a line.
static Str sink_text(Sink *s, bool *truncated) {
    Str all = {(const char *)s->buf.items, s->buf.len};
    *truncated = s->dropped || all.len > s->limit;
    if (!*truncated) return all;
    if (all.len > s->limit) all = str_sub(all, all.len - s->limit, all.len);
    usize nl = str_find_char(all, '\n');
    return nl == STR_NPOS ? all : str_sub(all, nl + 1, all.len);
}

// One request and its whole answer. `location` receives where a redirect points.
static bool exchange(Arena *arena, const HttpRequest *req, u32 timeout_ms, Sink *sink, int *status,
                     Str *location, Str *error) {
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    HttpCall *call = http_start(req, NULL, NULL);
    bool late = false;
    while (http_poll(call, sink_body, sink)) {
        if (os_now_ns() > deadline) {
            late = true;
            break;
        }
        os_sleep_ms(1);
    }
    *status = http_status(call);
    const char *problem = late ? "the service did not answer in time" : http_error(call);
    if (!problem && sink->over) problem = "the answer is too large";
    Str where;
    *location = S("");
    if (!problem && http_header(call, "location", &where)) *location = str_dup(arena, where);
    if (problem) host_fail(arena, error, "%s", problem);
    http_free(call);
    return !problem;
}

bool hosting_send(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
                  Str *error) {
    *out = (HostResponse){0};
    if (c->token.len && !hosting_token_allowed(req->url, c->api_base))
        return host_fail(arena, error, "the token is only sent over https, to the service's API");
    if (c->token.len && !token_ok(c->token)) return host_fail(arena, error, "the token is not one");
    ArenaMark scratch = scratch_begin(arena);
    HttpHeader headers[5];
    u32 n = 0;
    headers[n++] = (HttpHeader){S("User-Agent"), S("wye")};
    if (c->provider == HOST_GITHUB) {
        headers[n++] = (HttpHeader){S("Accept"), S("application/vnd.github+json")};
        headers[n++] = (HttpHeader){S("X-GitHub-Api-Version"), S("2022-11-28")};
    } else {
        headers[n++] = (HttpHeader){S("Accept"), S("application/json")};
    }
    if (c->token.len)
        headers[n++] = (HttpHeader){S("Authorization"),
                                    str_fmt(scratch.arena, "Bearer %.*s", STR_ARG(c->token))};
    if (req->body.len) headers[n++] = (HttpHeader){S("Content-Type"), S("application/json")};
    u32 timeout = c->timeout_ms ? c->timeout_ms : HOST_DEFAULT_TIMEOUT_MS;
    HttpRequest http = {
        .method = req->method,
        .url = req->url,
        .headers = headers,
        .header_count = n,
        .body = req->body,
        .body_limit = req->text ? 0 : HOST_MAX_RESPONSE,
        // Later than the exchange's own deadline, which then always says what happened.
        .idle_timeout_ms = timeout + 1000,
    };
    Sink sink = {.limit = req->text ? HOST_MAX_LOG : HOST_MAX_RESPONSE, .tail = req->text};
    Str location;
    bool ok = exchange(scratch.arena, &http, timeout, &sink, &out->status, &location, error);
    bool moved = out->status == 301 || out->status == 302 || out->status == 303 ||
                 out->status == 307 || out->status == 308;
    if (ok && req->text && moved) {
        // A log is kept elsewhere, at an address that is itself the permission to read it:
        // the token does not follow.
        array_clear(&sink.buf);
        if (!secure_url(location)) {
            ok = host_fail(scratch.arena, error,
                           "the service pointed to an address that is not https");
        } else {
            http.url = location;
            http.method = "GET";
            http.header_count = 1;
            http.body = S("");
            ok = exchange(scratch.arena, &http, timeout, &sink, &out->status, &location, error);
        }
    }
    if (ok) {
        Str body = {(const char *)sink.buf.items, sink.buf.len};
        if (req->text) body = sink_text(&sink, &out->truncated);
        out->body = str_dup(arena, body);
    } else if (error) {
        *error = str_dup(arena, *error);
    }
    array_free(&sink.buf);
    scratch_end(scratch);
    return ok;
}

// An exchange whose answer must be a success.
bool host_ask(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
              Str *error) {
    if (!hosting_send(arena, c, req, out, error)) return false;
    if (out->status >= 200 && out->status <= 299) return true;
    Str m = hosting_error_message(arena, out->status, out->body, c->token);
    return host_fail(arena, error, "%.*s", STR_ARG(m));
}

bool host_bad_request(Arena *arena, Str *error) {
    return host_fail(arena, error,
                     "the request cannot be made: check the repository and the address");
}
// --- reviews ---------------------------------------------------------------------------------

static const char *draft_problem(const HostDraftComment *d) {
    if (!d->path.len || d->path.len > HOST_MAX_NAME) return "a comment names no file";
    if (!d->body.len) return "a comment is empty";
    if (d->body.len > HOST_MAX_TEXT) return "a comment is too long";
    if (!d->line) return "a comment is on no line";
    if (d->start_line >= d->line) return "a comment's lines are the wrong way round";
    return NULL;
}

const char *hosting_review_problem(const HostReview *review) {
    if (!host_sha_ok(review->commit_id)) return "the review names no commit";
    _Static_assert(HOST_MAX_DRAFTS == 500, "the message below names the bound");
    if (review->comment_count > HOST_MAX_DRAFTS) return "a review holds at most 500 comments";
    if (review->body.len > HOST_MAX_TEXT) return "the review is too long";
    if ((u32)review->event > HOST_REVIEW_REQUEST_CHANGES) return "the review is of no kind";
    if (review->event != HOST_REVIEW_APPROVE && !review->body.len && !review->comment_count)
        return "the review says nothing";
    for (u32 i = 0; i < review->comment_count; i++) {
        const char *problem = draft_problem(&review->comments[i]);
        if (problem) return problem;
    }
    return NULL;
}

// --- the verbs, each to the client's service ---------------------------------------------

static const HostVerbs *verbs(const HostClient *c) {
    return row(c->provider)->verbs;
}

bool hosting_fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error) {
    *login = S("");
    return verbs(c)->fetch_user(arena, c, login, error);
}

bool hosting_fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count,
                         Str *error) {
    *out = NULL;
    *count = 0;
    return verbs(c)->fetch_pulls(arena, c, out, count, error);
}

bool hosting_fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error) {
    *out = (HostPull){0};
    if (!number) return host_bad_request(arena, error);
    return verbs(c)->fetch_pull(arena, c, number, out, error);
}

bool hosting_fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                          Str *error) {
    *out = NULL;
    *count = 0;
    if (!host_sha_ok(sha)) return host_bad_request(arena, error);
    return verbs(c)->fetch_checks(arena, c, sha, out, count, error);
}

bool hosting_fetch_job_log(Arena *arena, const HostClient *c, Str job, Str *log, bool *truncated,
                           Str *error) {
    *log = S("");
    if (truncated) *truncated = false;
    if (!job.len || job.len > HOST_MAX_NAME) return host_bad_request(arena, error);
    return verbs(c)->fetch_job_log(arena, c, job, log, truncated, error);
}

bool hosting_rerun_job(Arena *arena, const HostClient *c, Str job, Str *error) {
    if (!hosting_service(c->provider)->rerun)
        return host_fail(arena, error, "%s cannot run one job again",
                         hosting_service(c->provider)->name);
    if (!job.len || job.len > HOST_MAX_NAME) return host_bad_request(arena, error);
    return verbs(c)->rerun_job(arena, c, job, error);
}

bool hosting_fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                           u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    if (!number) return host_bad_request(arena, error);
    return verbs(c)->fetch_threads(arena, c, number, out, count, error);
}

bool hosting_resolve_thread(Arena *arena, const HostClient *c, u32 number, Str thread_node_id,
                            bool resolved, Str *error) {
    if (!thread_node_id.len || thread_node_id.len > HOST_MAX_NAME)
        return host_bad_request(arena, error);
    return verbs(c)->resolve_thread(arena, c, number, thread_node_id, resolved, error);
}

bool hosting_fetch_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out,
                          u32 *count, Str *pull_node_id, Str *error) {
    *out = NULL;
    *count = 0;
    *pull_node_id = S("");
    if (!hosting_service(c->provider)->viewed)
        return host_fail(arena, error, "%s keeps no viewed marks",
                         hosting_service(c->provider)->name);
    return verbs(c)->fetch_viewed(arena, c, number, out, count, pull_node_id, error);
}

bool hosting_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path, bool viewed,
                        Str *error) {
    if (!hosting_service(c->provider)->viewed)
        return host_fail(arena, error, "%s keeps no viewed marks",
                         hosting_service(c->provider)->name);
    return verbs(c)->set_viewed(arena, c, pull_node_id, path, viewed, error);
}

bool hosting_fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                         Str *error) {
    *out = NULL;
    *count = 0;
    if (!number) return host_bad_request(arena, error);
    return verbs(c)->fetch_notes(arena, c, number, out, count, error);
}

bool hosting_post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                       Str *error) {
    *out = (HostNote){0};
    if (!number || !body.len || body.len > HOST_MAX_TEXT) return host_bad_request(arena, error);
    return verbs(c)->post_note(arena, c, number, body, out, error);
}

bool hosting_submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                           u64 *id, Str *error) {
    *id = 0;
    if (!number || !host_client_ok(c, c->provider == HOST_GITLAB))
        return host_fail(arena, error, "there is no such %s", hosting_service(c->provider)->pull);
    const char *problem = hosting_review_problem(review);
    if (problem) return host_fail(arena, error, "%s", problem);
    return verbs(c)->submit_review(arena, c, number, review, id, error);
}

bool hosting_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str thread_node_id,
                   Str body, HostComment *out, Str *error) {
    *out = (HostComment){0};
    if (!number || !body.len || body.len > HOST_MAX_TEXT) return host_bad_request(arena, error);
    return verbs(c)->reply(arena, c, number, comment, thread_node_id, body, out, error);
}
