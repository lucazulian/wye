// The provider behind net/hosting.h: GitHub, through its REST API and, for what only that
// offers (resolved threads, viewed files), its GraphQL API. The one file that names it.
#include "net/hosting.h"

#include "base/array.h"
#include "base/json.h"
#include "net/http.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PUBLIC_HOST "github.com"
#define PUBLIC_API "https://api.github.com"
#define API_VERSION "2022-11-28"
#define MAX_ERROR_TEXT 200
#define MAX_REF_PATH 512
#define MAX_REF_DIGITS 7
#define MAX_ID 9007199254740992.0 // integers a JSON number holds exactly
#define MAX_LINE 100000000.0
#define CLI_TIMEOUT_MS 5000

static bool fail(Arena *arena, Str *error, const char *fmt, ...) WYE_PRINTF(3, 4);
static bool fail(Arena *arena, Str *error, const char *fmt, ...) {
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

static bool eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++)
        if (lower(a.ptr[i]) != lower(b.ptr[i])) return false;
    return true;
}

// --- the remote -----------------------------------------------------------------

// An owner, a repository or a user name: what goes into a URL's path unescaped.
static bool name_ok(Str s) {
    if (!s.len || s.len > 100 || str_eq(s, S(".")) || str_eq(s, S(".."))) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!is_alnum(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return true;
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
        if (!name_ok(str_sub(s, 0, at))) return false;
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
    usize slash = str_find_char(path, '/');
    if (slash == STR_NPOS) return false;
    Str owner = str_sub(path, 0, slash), repo = str_sub(path, slash + 1, path.len);
    if (str_ends_with(repo, S(".git"))) repo = str_sub(repo, 0, repo.len - 4);
    // A third path part leaves a "/" in the name, which no name holds.
    if (!name_ok(owner) || !name_ok(repo)) return false;
    char *h = str_cstr(arena, host);
    for (usize i = 0; i < host.len; i++) h[i] = lower(h[i]);
    out->host = (Str){h, host.len};
    out->owner = str_dup(arena, owner);
    out->repo = str_dup(arena, repo);
    return true;
}

Str hosting_remote_url(Arena *arena, const HostRemote *r, HostRemoteForm form) {
    const char *fmt = form == HOST_REMOTE_SCP   ? "git@%.*s:%.*s/%.*s.git"
                      : form == HOST_REMOTE_SSH ? "ssh://git@%.*s/%.*s/%.*s.git"
                                                : "https://%.*s/%.*s/%.*s.git";
    return str_fmt(arena, fmt, STR_ARG(r->host), STR_ARG(r->owner), STR_ARG(r->repo));
}

// A branch's name in a URL's path: what is not a letter, a digit or one of -._~/ escaped.
static Str url_path_escape(Arena *arena, Str s) {
    char *out = arena_push(arena, s.len * 3 + 1, 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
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
    return str_fmt(arena, "https://%.*s/%.*s/%.*s/compare/%.*s...%.*s?expand=1",
                   STR_ARG(remote->host), STR_ARG(remote->owner), STR_ARG(remote->repo),
                   STR_ARG(url_path_escape(arena, base)), STR_ARG(url_path_escape(arena, branch)));
}

Str hosting_api_base(Arena *arena, Str host) {
    if (eq_nocase(host, S(PUBLIC_HOST))) return S(PUBLIC_API);
    return str_fmt(arena, "https://%.*s/api/v3", STR_ARG(host));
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

bool hosting_token(Arena *arena, const HostTokenSource *src, Str *token, Str *error) {
    *token = S("");
    static const char *const k_names[] = {"GH_TOKEN", "GITHUB_TOKEN"};
    for (usize i = 0; i < ARRAY_LEN(k_names); i++) {
        const char *v = src->env ? src->env(src->user, k_names[i]) : real_env(NULL, k_names[i]);
        Str t = str_trim(str_from_cstr(v ? v : ""));
        if (!t.len) continue;
        if (!token_ok(t)) return fail(arena, error, "%s does not hold a token", k_names[i]);
        *token = str_dup(arena, t);
        return true;
    }
    if (!src->use_cli)
        return fail(arena, error, "no token: set GH_TOKEN or GITHUB_TOKEN in the environment");
    ArenaMark scratch = scratch_begin(arena);
    const char *cli = src->cli ? src->cli : "gh";
    char *argv[6] = {(char *)cli, "auth", "token", NULL, NULL, NULL};
    if (src->host.len && host_ok(src->host) && !eq_nocase(src->host, S(PUBLIC_HOST))) {
        argv[3] = "--hostname";
        argv[4] = str_cstr(scratch.arena, src->host);
    }
    char out[HOST_MAX_TOKEN + 64], err[256];
    usize len = 0;
    int code = process_capture(argv, out, sizeof out, &len, err, sizeof err, CLI_TIMEOUT_MS);
    Str t = str_trim((Str){out, len});
    bool ok = code == 0 && token_ok(t);
    if (ok) *token = str_dup(arena, t);
    // The program's answer is a secret: it stays nowhere but in the caller's arena.
    memset(out, 0, sizeof out);
    scratch_end(scratch);
    if (!ok) return fail(arena, error, "no token: set GH_TOKEN, or sign in with `gh auth login`");
    return true;
}

bool hosting_token_allowed(Str url) {
    HttpUrl u;
    if (!http_parse_url(url, &u)) return false;
    if (u.https) return true;
    Str host = str_from_cstr(u.host);
    return str_eq(host, S("127.0.0.1")) || eq_nocase(host, S("localhost"));
}

// --- text from the other side -----------------------------------------------------

// A copy of at most max bytes, cut between two characters.
static Str bounded(Arena *arena, Str s, usize max) {
    if (s.len > max) {
        usize cut = max;
        while (cut > 0 && ((u8)s.ptr[cut] & 0xc0) == 0x80) cut--;
        s.len = cut;
    }
    return str_dup(arena, s);
}

// A text field: a body, kept as it is.
static Str text_field(Arena *arena, const JsonValue *v, const char *key) {
    return bounded(arena, json_str(json_get(v, key), S("")), HOST_MAX_TEXT);
}

// A one-line field: a title, a login, a path, a ref. Control characters become spaces.
static Str name_of(Arena *arena, const JsonValue *v) {
    Str s = bounded(arena, json_str(v, S("")), HOST_MAX_NAME);
    char *p = (char *)s.ptr;
    for (usize i = 0; i < s.len; i++)
        if ((u8)p[i] < ' ' || p[i] == 0x7f) p[i] = ' ';
    return s;
}

static Str name_field(Arena *arena, const JsonValue *v, const char *key) {
    return name_of(arena, json_get(v, key));
}

// A page for a browser: only http(s), without spaces, else empty.
static Str url_field(Arena *arena, const JsonValue *v, const char *key) {
    Str s = json_str(json_get(v, key), S(""));
    if (s.len > HOST_MAX_NAME) return S("");
    if (!str_starts_with(s, S("https://")) && !str_starts_with(s, S("http://"))) return S("");
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] <= ' ' || s.ptr[i] == 0x7f) return S("");
    return str_dup(arena, s);
}

// A positive whole number no larger than max, else 0.
static u64 whole(const JsonValue *v, f64 max) {
    if (!v || v->type != JSON_NUMBER) return 0;
    f64 n = v->number;
    if (!(n >= 1 && n <= max) || n != (f64)(u64)n) return 0;
    return (u64)n;
}

static u64 id_field(const JsonValue *v, const char *key) {
    return whole(json_get(v, key), MAX_ID);
}

static u32 line_field(const JsonValue *v, const char *key) {
    return (u32)whole(json_get(v, key), MAX_LINE);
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

static i64 time_field(const JsonValue *v, const char *key) {
    i64 t;
    return hosting_time_parse(json_str(json_get(v, key), S("")), &t) && t > 0 ? t : 0;
}

static JsonValue *parse_json(Arena *scratch, Arena *arena, Str json, JsonType type, Str *error) {
    if (json.len > HOST_MAX_RESPONSE) {
        fail(arena, error, "the answer is too large");
        return NULL;
    }
    JsonValue *v = json_parse(scratch, json, NULL);
    if (!v || v->type != type) {
        fail(arena, error, "the answer is not what was asked for");
        return NULL;
    }
    return v;
}

static void clean_line(char *p, usize len) {
    for (usize i = 0; i < len; i++)
        if ((u8)p[i] < ' ' || p[i] == 0x7f) p[i] = ' ';
}

// One bounded line out of a message of the other side, without the token.
static Str message_text(Arena *arena, Str message, Str token) {
    Str m = bounded(arena, str_trim(message), MAX_ERROR_TEXT);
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
        message = message_text(arena, json_str(json_get(v, "message"), S("")), token);
    }
    scratch_end(scratch);
    if (message.len) return str_fmt(arena, "%d: %.*s", status, STR_ARG(message));
    return str_fmt(arena, "status %d", status);
}

// --- requests ---------------------------------------------------------------------------

static bool client_ok(const HostClient *c) {
    HttpUrl u;
    Str b = c->api_base;
    if (!b.len || b.len > HOST_MAX_NAME || str_ends_with(b, S("/"))) return false;
    if (str_find_char(b, '?') != STR_NPOS || str_find_char(b, '#') != STR_NPOS) return false;
    return http_parse_url(b, &u) && name_ok(c->owner) && name_ok(c->repo);
}

static u32 page_size(const HostClient *c) {
    return c->page ? MIN(c->page, (u32)HOST_PAGE) : HOST_PAGE;
}

static bool req_repo(Arena *arena, const HostClient *c, const char *method, Str tail,
                     HostRequest *out) {
    *out = (HostRequest){0};
    if (!client_ok(c)) return false;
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
    if (!client_ok(c)) return false;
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
    const JsonValue *root = parse_json(scratch, arena, json, JSON_OBJECT, error);
    if (!root) return NULL;
    const JsonValue *errors = json_get(root, "errors");
    if (errors && errors->type == JSON_ARRAY && errors->item_count) {
        Str m =
            message_text(arena, json_str(json_get(json_at(errors, 0), "message"), S("")), S(""));
        fail(arena, error, "the service refused: %.*s", STR_ARG(m));
        return NULL;
    }
    const JsonValue *data = json_get(root, "data");
    if (!data || data->type != JSON_OBJECT) {
        fail(arena, error, "the answer is not what was asked for");
        return NULL;
    }
    return data;
}

static const JsonValue *graphql_pull(Arena *scratch, Arena *arena, Str json, Str *error) {
    const JsonValue *data = graphql_data(scratch, arena, json, error);
    if (!data) return NULL;
    const JsonValue *pull = json_path(data, "repository.pullRequest");
    if (!pull || pull->type != JSON_OBJECT) {
        fail(arena, error, "there is no such pull request");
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

bool hosting_parse_done(Arena *arena, Str json, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    bool ok = graphql_data(scratch.arena, arena, json, error) != NULL;
    scratch_end(scratch);
    return ok;
}

// --- the signed-in user -------------------------------------------------------------

bool hosting_req_user(Arena *arena, const HostClient *c, HostRequest *out) {
    *out = (HostRequest){0};
    if (!client_ok(c)) return false;
    out->method = "GET";
    out->url = str_fmt(arena, "%.*s/user", STR_ARG(c->api_base));
    return true;
}

bool hosting_parse_user(Arena *arena, Str json, Str *login, Str *error) {
    *login = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *login = name_field(arena, v, "login");
    scratch_end(scratch);
    if (v && !login->len) return fail(arena, error, "the answer names no user");
    return v != NULL;
}

// --- pull requests --------------------------------------------------------------------

static bool pull_from(Arena *arena, const JsonValue *v, HostPull *p) {
    *p = (HostPull){0};
    const JsonValue *head = json_get(v, "head");
    u64 number = whole(json_get(v, "number"), (f64)UINT32_MAX);
    if (!number || !head) return false;
    p->number = (u32)number;
    p->head_ref = name_field(arena, head, "ref");
    p->head_sha = name_field(arena, head, "sha");
    if (!p->head_ref.len || !p->head_sha.len) return false;
    p->title = name_field(arena, v, "title");
    p->author = name_field(arena, json_get(v, "user"), "login");
    p->base_ref = name_field(arena, json_get(v, "base"), "ref");
    p->node_id = name_field(arena, v, "node_id");
    p->url = url_field(arena, v, "html_url");
    p->body = text_field(arena, v, "body");
    p->draft = json_bool(json_get(v, "draft"), false);
    p->updated = time_field(v, "updated_at");
    const JsonValue *reviewers = json_get(v, "requested_reviewers");
    u32 n = reviewers && reviewers->type == JSON_ARRAY ? reviewers->item_count : 0;
    n = MIN(n, (u32)HOST_MAX_REVIEWERS);
    p->reviewers = arena_alloc_n(arena, Str, n ? n : 1);
    for (u32 i = 0; i < n; i++) {
        Str login = name_field(arena, reviewers->items[i], "login");
        if (login.len) p->reviewers[p->reviewer_count++] = login;
    }
    return true;
}

HostPullKind hosting_pull_kind(const HostPull *pull, Str login) {
    if (!login.len) return HOST_PULL_OTHER;
    if (eq_nocase(pull->author, login)) return HOST_PULL_MINE;
    for (u32 i = 0; i < pull->reviewer_count; i++)
        if (eq_nocase(pull->reviewers[i], login)) return HOST_PULL_TO_REVIEW;
    return HOST_PULL_OTHER;
}

bool hosting_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out) {
    ArenaMark scratch = scratch_begin(arena);
    Str tail =
        str_fmt(scratch.arena, "pulls?state=open&sort=updated&direction=desc&per_page=%u&page=%u",
                page_size(c), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

bool hosting_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_PULLS);
        *out = arena_alloc_n(arena, HostPull, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (pull_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool hosting_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out) {
    *out = (HostRequest){0};
    ArenaMark scratch = scratch_begin(arena);
    bool ok = number && req_repo(arena, c, "GET", str_fmt(scratch.arena, "pulls/%u", number), out);
    scratch_end(scratch);
    return ok;
}

bool hosting_parse_pull(Arena *arena, Str json, HostPull *out, Str *error) {
    *out = (HostPull){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && pull_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostPull){0};
        return fail(arena, error, "the answer is not a pull request");
    }
    return ok;
}

// --- checks -----------------------------------------------------------------------------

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

static bool sha_ok(Str sha) {
    if (sha.len < 7 || sha.len > 64) return false;
    for (usize i = 0; i < sha.len; i++) {
        char c = lower(sha.ptr[i]);
        if (!is_digit(c) && !(c >= 'a' && c <= 'f')) return false;
    }
    return true;
}

bool hosting_req_checks(Arena *arena, const HostClient *c, Str sha, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    if (!sha_ok(sha)) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "commits/%.*s/check-runs?per_page=%u&page=%u", STR_ARG(sha),
                       page_size(c), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

static bool check_from(Arena *arena, const JsonValue *v, HostCheck *k) {
    *k = (HostCheck){0};
    k->id = id_field(v, "id");
    k->name = name_field(arena, v, "name");
    if (!k->id || !k->name.len) return false;
    k->status = name_field(arena, v, "status");
    k->conclusion = name_field(arena, v, "conclusion");
    k->state = hosting_check_state(k->status, k->conclusion);
    k->started = time_field(v, "started_at");
    k->completed = time_field(v, "completed_at");
    k->url = url_field(arena, v, "html_url");
    k->has_log = str_eq(json_str(json_path(v, "app.slug"), S("")), S("github-actions"));
    return true;
}

bool hosting_parse_checks(Arena *arena, Str json, HostCheck **out, u32 *count, u32 *total,
                          Str *error) {
    *out = NULL;
    *count = *total = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    const JsonValue *runs = json_get(v, "check_runs");
    bool ok = runs && runs->type == JSON_ARRAY;
    if (ok) {
        u32 n = MIN(runs->item_count, (u32)HOST_MAX_CHECKS);
        *out = arena_alloc_n(arena, HostCheck, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (check_from(arena, runs->items[i], &(*out)[*count])) (*count)++;
        *total = (u32)whole(json_get(v, "total_count"), (f64)UINT32_MAX);
        if (*total < *count) *total = *count;
    }
    scratch_end(scratch);
    if (v && !ok) return fail(arena, error, "the answer holds no checks");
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

bool hosting_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    if (!req_job(arena, c, job, "GET", "logs", out)) return false;
    out->text = true;
    return true;
}

bool hosting_req_job_rerun(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    return req_job(arena, c, job, "POST", "rerun", out);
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
            if (c == 0x1b) {
                i += log_escape(line, i);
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

// --- review comments -----------------------------------------------------------------------

static bool comment_from(Arena *arena, const JsonValue *v, HostComment *c) {
    *c = (HostComment){0};
    c->id = id_field(v, "id");
    c->path = name_field(arena, v, "path");
    if (!c->id || !c->path.len) return false;
    c->in_reply_to = id_field(v, "in_reply_to_id");
    c->line = line_field(v, "line");
    c->start_line = line_field(v, "start_line");
    c->side =
        str_eq(json_str(json_get(v, "side"), S("")), S("LEFT")) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
    c->body = text_field(arena, v, "body");
    c->author = name_field(arena, json_get(v, "user"), "login");
    c->created = time_field(v, "created_at");
    c->commit_id = name_field(arena, v, "commit_id");
    c->url = url_field(arena, v, "html_url");
    return true;
}

bool hosting_req_comments(Arena *arena, const HostClient *c, u32 number, u32 page,
                          HostRequest *out) {
    *out = (HostRequest){0};
    if (!number) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail =
        str_fmt(scratch.arena, "pulls/%u/comments?sort=created&direction=asc&per_page=%u&page=%u",
                number, page_size(c), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

// --- the conversation ------------------------------------------------------------------------

static bool note_from(Arena *arena, const JsonValue *v, HostNote *n) {
    *n = (HostNote){0};
    n->id = id_field(v, "id");
    if (!n->id) return false;
    n->body = text_field(arena, v, "body");
    n->author = name_field(arena, json_get(v, "user"), "login");
    n->created = time_field(v, "created_at");
    n->url = url_field(arena, v, "html_url");
    return true;
}

bool hosting_req_notes(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str tail = str_fmt(scratch.arena, "issues/%u/comments?per_page=%u&page=%u", number,
                       page_size(c), MAX(page, 1u));
    bool ok = req_repo(arena, c, "GET", tail, out);
    scratch_end(scratch);
    return ok;
}

bool hosting_parse_notes(Arena *arena, Str json, HostNote **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, HostNote, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (note_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool hosting_parse_note(Arena *arena, Str json, HostNote *out, Str *error) {
    *out = (HostNote){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && note_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostNote){0};
        return fail(arena, error, "the answer is not a comment");
    }
    return ok;
}

bool hosting_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out) {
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

bool hosting_parse_comments(Arena *arena, Str json, HostComment **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_COMMENTS);
        *out = arena_alloc_n(arena, HostComment, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (comment_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool hosting_parse_comment(Arena *arena, Str json, HostComment *out, Str *error) {
    *out = (HostComment){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && comment_from(arena, v, out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostComment){0};
        return fail(arena, error, "the answer is not a comment");
    }
    return ok;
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
        {.name = "first", .number = page_size(c)},
        {.name = "after", .text = cursor, .null = !cursor.len},
    };
    return req_graphql(arena, c, query, vars, ARRAY_LEN(vars), out);
}

bool hosting_req_thread_states(Arena *arena, const HostClient *c, u32 number, Str cursor,
                               HostRequest *out) {
    return req_page(arena, c, k_query_threads, number, cursor, out);
}

bool hosting_parse_thread_states(Arena *arena, Str json, HostThreadState **out, u32 *count,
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
            HostThreadState s = {.node_id = name_field(arena, node, "id")};
            s.resolved = json_bool(json_get(node, "isResolved"), false);
            s.first_comment = id_field(json_at(json_path(node, "comments.nodes"), 0), "databaseId");
            if (s.node_id.len) (*out)[(*count)++] = s;
        }
        *next = next_cursor(arena, threads);
    }
    scratch_end(scratch);
    if (pull && !ok) return fail(arena, error, "the answer holds no threads");
    return ok;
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

bool hosting_req_thread_resolve(Arena *arena, const HostClient *c, Str thread_node_id,
                                bool resolved, HostRequest *out) {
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

bool hosting_req_viewed(Arena *arena, const HostClient *c, u32 number, Str cursor,
                        HostRequest *out) {
    return req_page(arena, c, k_query_viewed, number, cursor, out);
}

bool hosting_parse_viewed(Arena *arena, Str json, HostFileView **out, u32 *count, Str *pull_node_id,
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
            HostFileView f = {.path = name_field(arena, node, "path")};
            f.state = str_eq(state, S("VIEWED"))      ? HOST_VIEWED
                      : str_eq(state, S("DISMISSED")) ? HOST_VIEWED_DISMISSED
                                                      : HOST_UNVIEWED;
            if (f.path.len) (*out)[(*count)++] = f;
        }
        *pull_node_id = name_field(arena, pull, "id");
        *next = next_cursor(arena, files);
    }
    scratch_end(scratch);
    if (pull && !ok) return fail(arena, error, "the answer holds no files");
    return ok;
}

bool hosting_req_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path,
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

static const char *draft_problem(const HostDraftComment *d) {
    if (!d->path.len || d->path.len > HOST_MAX_NAME) return "a comment names no file";
    if (!d->body.len) return "a comment is empty";
    if (d->body.len > HOST_MAX_TEXT) return "a comment is too long";
    if (!d->line) return "a comment is on no line";
    if (d->start_line >= d->line) return "a comment's lines are the wrong way round";
    return NULL;
}

static const char *side_name(HostSide side) {
    return side == HOST_SIDE_LEFT ? "LEFT" : "RIGHT";
}

bool hosting_req_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                        HostRequest *out, Str *error) {
    *out = (HostRequest){0};
    if (!number || !client_ok(c)) return fail(arena, error, "there is no such pull request");
    if (!sha_ok(review->commit_id)) return fail(arena, error, "the review names no commit");
    if (review->comment_count > HOST_MAX_DRAFTS)
        return fail(arena, error, "a review holds at most %d comments", HOST_MAX_DRAFTS);
    if (review->body.len > HOST_MAX_TEXT) return fail(arena, error, "the review is too long");
    if (review->event != HOST_REVIEW_APPROVE && !review->body.len && !review->comment_count)
        return fail(arena, error, "the review says nothing");
    for (u32 i = 0; i < review->comment_count; i++) {
        const char *problem = draft_problem(&review->comments[i]);
        if (problem) return fail(arena, error, "%s", problem);
    }
    static const char *const k_events[] = {
        [HOST_REVIEW_COMMENT] = "COMMENT",
        [HOST_REVIEW_APPROVE] = "APPROVE",
        [HOST_REVIEW_REQUEST_CHANGES] = "REQUEST_CHANGES",
    };
    if ((u32)review->event >= ARRAY_LEN(k_events))
        return fail(arena, error, "the review is of no kind");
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

bool hosting_parse_review(Arena *arena, Str json, u64 *id, Str *error) {
    *id = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *id = id_field(v, "id");
    scratch_end(scratch);
    if (v && !*id) return fail(arena, error, "the answer is not a review");
    return v != NULL;
}

bool hosting_req_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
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
    if (problem) fail(arena, error, "%s", problem);
    http_free(call);
    return !problem;
}

bool hosting_send(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
                  Str *error) {
    *out = (HostResponse){0};
    if (c->token.len && !hosting_token_allowed(req->url))
        return fail(arena, error, "the token is only sent over https");
    if (c->token.len && !token_ok(c->token)) return fail(arena, error, "the token is not one");
    ArenaMark scratch = scratch_begin(arena);
    HttpHeader headers[5];
    u32 n = 0;
    headers[n++] = (HttpHeader){S("User-Agent"), S("wye")};
    headers[n++] = (HttpHeader){S("Accept"), S("application/vnd.github+json")};
    headers[n++] = (HttpHeader){S("X-GitHub-Api-Version"), S(API_VERSION)};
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
        if (!hosting_token_allowed(location)) {
            ok = fail(scratch.arena, error, "the service pointed to an address that is not https");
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
static bool ask(Arena *arena, const HostClient *c, const HostRequest *req, HostResponse *out,
                Str *error) {
    if (!hosting_send(arena, c, req, out, error)) return false;
    if (out->status >= 200 && out->status <= 299) return true;
    Str m = hosting_error_message(arena, out->status, out->body, c->token);
    return fail(arena, error, "%.*s", STR_ARG(m));
}

static bool bad_request(Arena *arena, Str *error) {
    return fail(arena, error, "the request cannot be made: check the repository and the address");
}

bool hosting_fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error) {
    *login = S("");
    HostRequest req;
    HostResponse res;
    if (!hosting_req_user(arena, c, &req)) return bad_request(arena, error);
    return ask(arena, c, &req, &res, error) && hosting_parse_user(arena, res.body, login, error);
}

bool hosting_fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count,
                         Str *error) {
    *out = NULL;
    *count = 0;
    Array(HostPull) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_PULLS; page++) {
        HostRequest req;
        HostResponse res;
        HostPull *got = NULL;
        u32 n = 0;
        if (!hosting_req_pulls(arena, c, page, &req)) ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_pulls(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_PULLS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = arena_alloc_n(arena, HostPull, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
    }
    array_free(&all);
    return ok;
}

bool hosting_fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error) {
    *out = (HostPull){0};
    HostRequest req;
    HostResponse res;
    if (!hosting_req_pull(arena, c, number, &req)) return bad_request(arena, error);
    return ask(arena, c, &req, &res, error) && hosting_parse_pull(arena, res.body, out, error);
}

bool hosting_fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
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
        if (!hosting_req_checks(arena, c, sha, page, &req)) ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_checks(arena, res.body, &got, &n, &total, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_CHECKS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c) || all.len >= total) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = arena_alloc_n(arena, HostCheck, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
    }
    array_free(&all);
    return ok;
}

bool hosting_fetch_job_log(Arena *arena, const HostClient *c, u64 job, Str *log, bool *truncated,
                           Str *error) {
    *log = S("");
    if (truncated) *truncated = false;
    HostRequest req;
    HostResponse res;
    if (!hosting_req_job_log(arena, c, job, &req)) return bad_request(arena, error);
    if (!ask(arena, c, &req, &res, error)) return false;
    *log = res.body;
    if (truncated) *truncated = res.truncated;
    return true;
}

bool hosting_rerun_job(Arena *arena, const HostClient *c, u64 job, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!hosting_req_job_rerun(arena, c, job, &req)) return bad_request(arena, error);
    return ask(arena, c, &req, &res, error);
}

bool hosting_fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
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
        if (!hosting_req_comments(arena, c, number, page, &req)) ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_comments(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c)) break;
    }
    Str cursor = S("");
    while (ok && all.len && states.len < HOST_MAX_COMMENTS) {
        HostRequest req;
        HostResponse res;
        HostThreadState *got = NULL;
        u32 n = 0;
        if (!hosting_req_thread_states(arena, c, number, cursor, &req))
            ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_thread_states(arena, res.body, &got, &n, &cursor, error);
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
    return ask(arena, c, req, &res, error) && hosting_parse_done(arena, res.body, error);
}

bool hosting_resolve_thread(Arena *arena, const HostClient *c, Str thread_node_id, bool resolved,
                            Str *error) {
    HostRequest req;
    if (!hosting_req_thread_resolve(arena, c, thread_node_id, resolved, &req))
        return bad_request(arena, error);
    return change(arena, c, &req, error);
}

bool hosting_fetch_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out,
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
        if (!hosting_req_viewed(arena, c, number, cursor, &req)) ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_viewed(arena, res.body, &got, &n, pull_node_id, &cursor, error);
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

bool hosting_set_viewed(Arena *arena, const HostClient *c, Str pull_node_id, Str path, bool viewed,
                        Str *error) {
    HostRequest req;
    if (!hosting_req_set_viewed(arena, c, pull_node_id, path, viewed, &req))
        return bad_request(arena, error);
    return change(arena, c, &req, error);
}

bool hosting_submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                           u64 *id, Str *error) {
    *id = 0;
    HostRequest req;
    HostResponse res;
    if (!hosting_req_review(arena, c, number, review, &req, error)) return false;
    return ask(arena, c, &req, &res, error) && hosting_parse_review(arena, res.body, id, error);
}

bool hosting_fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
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
        if (!hosting_req_notes(arena, c, number, page, &req)) ok = bad_request(arena, error);
        ok = ok && ask(arena, c, &req, &res, error) &&
             hosting_parse_notes(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_COMMENTS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c)) break;
    }
    if (ok) {
        *out = arena_alloc_n(arena, HostNote, all.len ? all.len : 1);
        if (all.len) memcpy(*out, all.items, all.len * sizeof **out);
        *count = (u32)all.len;
    }
    array_free(&all);
    return ok;
}

bool hosting_post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                       Str *error) {
    *out = (HostNote){0};
    HostRequest req;
    HostResponse res;
    if (!hosting_req_note(arena, c, number, body, &req)) return bad_request(arena, error);
    return ask(arena, c, &req, &res, error) && hosting_parse_note(arena, res.body, out, error);
}

bool hosting_reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str body,
                   HostComment *out, Str *error) {
    *out = (HostComment){0};
    HostRequest req;
    HostResponse res;
    if (!hosting_req_reply(arena, c, number, comment, body, &req)) return bad_request(arena, error);
    return ask(arena, c, &req, &res, error) && hosting_parse_comment(arena, res.body, out, error);
}
