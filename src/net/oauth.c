#include "net/oauth.h"

#include "net/http_serve.h"

#include "base/secret.h"
#include "base/sha256.h"
#include "platform/os.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BROWSER_TIMEOUT_NS 600000000000ull // ten minutes to sign in

static void copy(char *out, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    if (n) memcpy(out, s.ptr, n); // an empty Str may have a NULL ptr
    out[n] = 0;
}

// A string member that fits, or "": what does not fit would be cut into something else.
static Str member(const JsonValue *v, const char *name, usize cap) {
    Str s = json_str(json_get(v, name), S(""));
    return s.len < cap ? s : S("");
}

// --- challenges ---------------------------------------------------------------------------------

static bool lower_eq(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char c = a.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != b[i]) return false;
    }
    return true;
}

static bool is_tchar(char c) {
    return c > ' ' && c < 0x7f && !strchr("()<>@,;:\\\"/[]?={}", c);
}

bool oauth_parse_challenge(Str h, OAuthChallenge *out) {
    *out = (OAuthChallenge){0};
    usize i = 0;
    bool bearer = false, found = false;
    while (i < h.len) {
        while (i < h.len && (h.ptr[i] == ' ' || h.ptr[i] == '\t' || h.ptr[i] == ',')) i++;
        usize start = i;
        while (i < h.len && is_tchar(h.ptr[i])) i++;
        Str word = str_sub(h, start, i);
        if (!word.len) {
            i++; // a character that has no place here
            continue;
        }
        while (i < h.len && (h.ptr[i] == ' ' || h.ptr[i] == '\t')) i++;
        if (i < h.len && h.ptr[i] == '=') {
            // A parameter of the scheme in force; "token68" values (a=b==) end at the comma.
            i++;
            while (i < h.len && (h.ptr[i] == ' ' || h.ptr[i] == '\t')) i++;
            char value[OAUTH_URL_MAX];
            usize n = 0;
            if (i < h.len && h.ptr[i] == '"') {
                i++;
                while (i < h.len && h.ptr[i] != '"') {
                    if (h.ptr[i] == '\\' && i + 1 < h.len) i++;
                    if (n + 1 < sizeof value) value[n++] = h.ptr[i];
                    i++;
                }
                i++;
            } else {
                while (i < h.len && h.ptr[i] != ',' && h.ptr[i] != ' ' && h.ptr[i] != '\t') {
                    if (n + 1 < sizeof value) value[n++] = h.ptr[i];
                    i++;
                }
            }
            value[n] = 0; // mutate: ignore (the value is used with its length, never as a C string)
            if (!bearer) continue;
            Str v = {value, n};
            if (lower_eq(word, "resource_metadata"))
                copy(out->resource_metadata, sizeof out->resource_metadata, v);
            else if (lower_eq(word, "scope"))
                copy(out->scope, sizeof out->scope, v);
            else if (lower_eq(word, "error"))
                copy(out->error, sizeof out->error, v);
        } else {
            bearer = lower_eq(word, "bearer"); // a scheme's name
            found |= bearer;
        }
    }
    return found;
}

// --- addresses ----------------------------------------------------------------------------------

// "https://Host:8443" of an address, and the rest from its path on (without a fragment).
static bool split_url(Str url, Str *origin, Str *rest) {
    usize scheme = str_find(url, S("://"));
    if (scheme == STR_NPOS) return false;
    usize hash = str_find_char(url, '#');
    if (hash != STR_NPOS) url = str_sub(url, 0, hash);
    for (usize i = 0; i < url.len; i++)
        if ((u8)url.ptr[i] <= ' ' || url.ptr[i] == 0x7f) return false; // not in an address
    usize at = scheme + 3, end = at;
    while (end < url.len && url.ptr[end] != '/' && url.ptr[end] != '?') end++;
    if (end == at) return false;
    *origin = str_sub(url, 0, end);
    *rest = str_sub(url, end, url.len);
    return true;
}

Str oauth_canonical_resource(Arena *arena, Str url) {
    Str origin, rest;
    if (!split_url(url, &origin, &rest)) return S("");
    char *o = str_cstr(arena, origin);
    for (char *p = o; *p; p++)
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    // RFC 8707: no query, as no fragment.
    usize q = str_find_char(rest, '?');
    if (q != STR_NPOS) rest.len = q;
    while (rest.len && rest.ptr[rest.len - 1] == '/') rest.len--;
    return str_fmt(arena, "%s%.*s", o, STR_ARG(rest));
}

bool oauth_url_allowed(Str url) {
    HttpUrl u;
    if (url.len >= OAUTH_URL_MAX || !http_parse_url(url, &u)) return false;
    if (u.https) return true;
    return !strcmp(u.host, "127.0.0.1") || !strcmp(u.host, "localhost") || !strcmp(u.host, "::1");
}

u32 oauth_resource_metadata_urls(Arena *arena, Str endpoint, Str named, Str *out, u32 cap) {
    u32 n = 0;
    if (named.len && n < cap) out[n++] = named;
    Str origin, rest;
    if (!split_url(endpoint, &origin, &rest)) return n;
    usize q = str_find_char(rest, '?');
    Str path = q == STR_NPOS ? rest : str_sub(rest, 0, q);
    while (path.len && path.ptr[path.len - 1] == '/') path.len--;
    if (path.len && n < cap)
        out[n++] = str_fmt(arena, "%.*s/.well-known/oauth-protected-resource%.*s", STR_ARG(origin),
                           STR_ARG(path));
    if (n < cap)
        out[n++] = str_fmt(arena, "%.*s/.well-known/oauth-protected-resource", STR_ARG(origin));
    return n;
}

u32 oauth_server_metadata_urls(Arena *arena, Str issuer, Str *out, u32 cap) {
    Str origin, rest;
    if (!split_url(issuer, &origin, &rest)) return 0;
    usize q = str_find_char(rest, '?');
    Str path = q == STR_NPOS ? rest : str_sub(rest, 0, q);
    while (path.len && path.ptr[path.len - 1] == '/') path.len--;
    u32 n = 0;
    if (path.len) {
        const char *forms[] = {"%.*s/.well-known/oauth-authorization-server%.*s",
                               "%.*s/.well-known/openid-configuration%.*s",
                               "%.*s%.*s/.well-known/openid-configuration"};
        for (u32 i = 0; i < 3 && n < cap; i++)
            out[n++] = str_fmt(arena, forms[i], STR_ARG(origin), STR_ARG(path));
    } else {
        if (n < cap)
            out[n++] =
                str_fmt(arena, "%.*s/.well-known/oauth-authorization-server", STR_ARG(origin));
        if (n < cap)
            out[n++] = str_fmt(arena, "%.*s/.well-known/openid-configuration", STR_ARG(origin));
    }
    return n;
}

// --- documents ----------------------------------------------------------------------------------

bool oauth_parse_resource(const JsonValue *v, OAuthResource *out) {
    *out = (OAuthResource){0};
    const JsonValue *servers = json_get(v, "authorization_servers");
    for (u32 i = 0; servers && servers->type == JSON_ARRAY && i < servers->item_count; i++) {
        Str s = json_str(servers->items[i], S(""));
        if (oauth_url_allowed(s)) {
            copy(out->authorization_server, sizeof out->authorization_server, s);
            break;
        }
    }
    const JsonValue *scopes = json_get(v, "scopes_supported");
    usize n = 0;
    for (u32 i = 0; scopes && scopes->type == JSON_ARRAY && i < scopes->item_count; i++) {
        Str s = json_str(scopes->items[i], S(""));
        bool clean = s.len > 0;
        for (usize k = 0; k < s.len && clean; k++) clean = (u8)s.ptr[k] > ' ' && s.ptr[k] != '"';
        if (!clean || n + s.len + 2 > sizeof out->scopes) continue;
        if (n) out->scopes[n++] = ' ';
        memcpy(out->scopes + n, s.ptr, s.len);
        n += s.len;
        out->scopes[n] = 0;
    }
    return out->authorization_server[0] != 0;
}

bool oauth_parse_server(const JsonValue *v, OAuthServer *out) {
    *out = (OAuthServer){0};
    if (!v || v->type != JSON_OBJECT) return false;
    copy(out->issuer, sizeof out->issuer, member(v, "issuer", OAUTH_URL_MAX));
    Str auth = member(v, "authorization_endpoint", OAUTH_URL_MAX);
    Str token = member(v, "token_endpoint", OAUTH_URL_MAX);
    Str reg = member(v, "registration_endpoint", OAUTH_URL_MAX);
    if (!oauth_url_allowed(auth) || !oauth_url_allowed(token)) return false;
    copy(out->authorization_endpoint, sizeof out->authorization_endpoint, auth);
    copy(out->token_endpoint, sizeof out->token_endpoint, token);
    if (oauth_url_allowed(reg))
        copy(out->registration_endpoint, sizeof out->registration_endpoint, reg);
    const JsonValue *methods = json_get(v, "code_challenge_methods_supported");
    for (u32 i = 0; methods && methods->type == JSON_ARRAY && i < methods->item_count; i++)
        out->s256 |= str_eq(json_str(methods->items[i], S("")), S("S256"));
    return true;
}

void oauth_registration_body(Str redirect_uri, Str scope, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "client_name");
    json_write_str(&w, S("Wye"));
    json_key(&w, "redirect_uris");
    json_begin_array(&w);
    json_write_str(&w, redirect_uri);
    json_end_array(&w);
    json_key(&w, "grant_types");
    json_begin_array(&w);
    json_write_str(&w, S("authorization_code"));
    json_write_str(&w, S("refresh_token"));
    json_end_array(&w);
    json_key(&w, "response_types");
    json_begin_array(&w);
    json_write_str(&w, S("code"));
    json_end_array(&w);
    json_key(&w, "token_endpoint_auth_method");
    json_write_str(&w, S("none"));
    json_key(&w, "application_type");
    json_write_str(&w, S("native"));
    if (scope.len) {
        json_key(&w, "scope");
        json_write_str(&w, scope);
    }
    json_end_object(&w);
}

bool oauth_parse_client(const JsonValue *v, OAuthClient *out) {
    *out = (OAuthClient){0};
    Str id = member(v, "client_id", sizeof out->client_id);
    if (!id.len) return false;
    copy(out->client_id, sizeof out->client_id, id);
    copy(out->client_secret, sizeof out->client_secret,
         member(v, "client_secret", sizeof out->client_secret));
    return true;
}

Str oauth_base64url(Arena *arena, const u8 *b, usize len) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    char *out = arena_alloc_n(
        arena, char,
        (len + 2) / 3 * 4 + 1); // mutate: ignore (a larger buffer than needed changes nothing)
    usize n = 0;
    for (usize i = 0; i < len; i += 3) {
        u32 v = (u32)b[i] << 16 | (i + 1 < len ? (u32)b[i + 1] << 8 : 0) |
                (i + 2 < len ? (u32)b[i + 2] : 0);
        out[n++] = k[v >> 18 & 63];
        out[n++] = k[v >> 12 & 63];
        if (i + 1 < len) out[n++] = k[v >> 6 & 63];
        if (i + 2 < len) out[n++] = k[v & 63];
    }
    out[n] = 0;
    return (Str){out, n};
}

void oauth_pkce_challenge(Str verifier, char challenge[44]) {
    Sha256 h;
    u8 digest[32];
    sha256_init(&h);
    sha256_update(&h, verifier.ptr, verifier.len);
    sha256_final(&h, digest);
    ArenaMark scratch = scratch_begin(NULL);
    Str s = oauth_base64url(scratch.arena, digest, sizeof digest);
    copy(challenge, 44, s);
    scratch_end(scratch);
}

void oauth_pkce(char verifier[44], char challenge[44]) {
    u8 bytes[32];
    os_random(bytes, sizeof bytes);
    ArenaMark scratch = scratch_begin(NULL);
    copy(verifier, 44, oauth_base64url(scratch.arena, bytes, sizeof bytes));
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
    oauth_pkce_challenge(str_from_cstr(verifier), challenge);
}

static Str add_param(Arena *arena, Str to, const char *name, Str value) {
    if (!value.len) return to;
    return str_fmt(arena, "%.*s%s%s=%.*s", STR_ARG(to), to.len ? "&" : "", name,
                   STR_ARG(http_form_encode(arena, value)));
}

Str oauth_authorize_url(Arena *arena, const OAuthServer *server, const OAuthRequestParams *p) {
    Str q = S("");
    q = add_param(arena, q, "response_type", S("code"));
    q = add_param(arena, q, "client_id", p->client_id);
    q = add_param(arena, q, "redirect_uri", p->redirect_uri);
    q = add_param(arena, q, "scope", p->scope);
    q = add_param(arena, q, "state", p->state);
    q = add_param(arena, q, "code_challenge", p->challenge);
    q = add_param(arena, q, "code_challenge_method", S("S256"));
    q = add_param(arena, q, "resource", p->resource);
    Str base = str_from_cstr(server->authorization_endpoint);
    return str_fmt(arena, "%.*s%c%.*s", STR_ARG(base),
                   str_find_char(base, '?') == STR_NPOS ? '?' : '&', STR_ARG(q));
}

Str oauth_code_body(Arena *arena, const OAuthRequestParams *p, Str code, Str verifier) {
    Str b = S("");
    b = add_param(arena, b, "grant_type", S("authorization_code"));
    b = add_param(arena, b, "code", code);
    b = add_param(arena, b, "redirect_uri", p->redirect_uri);
    b = add_param(arena, b, "client_id", p->client_id);
    b = add_param(arena, b, "client_secret", p->client_secret);
    b = add_param(arena, b, "code_verifier", verifier);
    b = add_param(arena, b, "resource", p->resource);
    return b;
}

Str oauth_refresh_body(Arena *arena, Str client_id, Str client_secret, Str refresh_token,
                       Str resource) {
    Str b = S("");
    b = add_param(arena, b, "grant_type", S("refresh_token"));
    b = add_param(arena, b, "refresh_token", refresh_token);
    b = add_param(arena, b, "client_id", client_id);
    b = add_param(arena, b, "client_secret", client_secret);
    b = add_param(arena, b, "resource", resource);
    return b;
}

bool oauth_parse_token(const JsonValue *v, i64 now_ms, OAuthToken *out, char *error,
                       usize error_cap) {
    *out = (OAuthToken){0};
    if (error_cap) error[0] = 0;
    Str why = json_str(json_get(v, "error"), S(""));
    if (why.len) {
        Str more = json_str(json_get(v, "error_description"), S(""));
        if (error_cap)
            snprintf(error, error_cap, "%.*s%s%.*s", (int)MIN(why.len, 80), why.ptr,
                     more.len ? ": " : "", (int)MIN(more.len, 300), more.ptr);
        return false;
    }
    Str access = member(v, "access_token", sizeof out->access_token);
    Str type = json_str(json_get(v, "token_type"), S("Bearer"));
    if (!access.len || !lower_eq(type, "bearer")) return false;
    for (usize i = 0; i < access.len; i++)
        if ((u8)access.ptr[i] <= ' ' || (u8)access.ptr[i] >= 0x7f) return false;
    copy(out->access_token, sizeof out->access_token, access);
    Str refresh = member(v, "refresh_token", sizeof out->refresh_token);
    bool clean = true;
    for (usize i = 0; i < refresh.len && clean; i++)
        clean = (u8)refresh.ptr[i] > ' ' && (u8)refresh.ptr[i] < 0x7f;
    if (clean) copy(out->refresh_token, sizeof out->refresh_token, refresh);
    copy(out->scope, sizeof out->scope, member(v, "scope", sizeof out->scope));
    const JsonValue *expires = json_get(v, "expires_in");
    if (expires && expires->type == JSON_NUMBER && expires->number > 0 &&
        expires->number < 10.0 * 365 * 86400)
        out->expires_at_ms = now_ms + (i64)(expires->number * 1000.0);
    return true;
}

// --- the store ----------------------------------------------------------------------------------

Str oauth_store_path(Arena *arena, const char *dir, Str resource) {
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, resource.ptr, resource.len);
    sha256_finish(&h, hex);
    hex[24] = 0;
    return str_fmt(arena, "%s/%s.json", dir, hex);
}

bool oauth_store_read(const char *path, OAuthStore *out) {
    *out = (OAuthStore){0};
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool ok = os_read_file(scratch.arena, path, &text) && text.len < OAUTH_DOC_MAX;
    const JsonValue *v = ok ? json_parse(scratch.arena, text, NULL) : NULL;
    ok = v && v->type == JSON_OBJECT;
    if (ok) {
        copy(out->resource, sizeof out->resource, member(v, "resource", sizeof out->resource));
        copy(out->token_endpoint, sizeof out->token_endpoint,
             member(v, "token_endpoint", sizeof out->token_endpoint));
        copy(out->client_id, sizeof out->client_id, member(v, "client_id", sizeof out->client_id));
        copy(out->client_secret, sizeof out->client_secret,
             member(v, "client_secret", sizeof out->client_secret));
        copy(out->redirect_uri, sizeof out->redirect_uri,
             member(v, "redirect_uri", sizeof out->redirect_uri));
        copy(out->token.access_token, sizeof out->token.access_token,
             member(v, "access_token", sizeof out->token.access_token));
        copy(out->token.refresh_token, sizeof out->token.refresh_token,
             member(v, "refresh_token", sizeof out->token.refresh_token));
        copy(out->token.scope, sizeof out->token.scope,
             member(v, "scope", sizeof out->token.scope));
        out->token.expires_at_ms = json_int(json_get(v, "expires_at_ms"), 0);
        if (!oauth_url_allowed(str_from_cstr(out->token_endpoint))) out->token_endpoint[0] = 0;
    }
    scratch_end(scratch);
    return ok && out->client_id[0];
}

static void put(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(value));
}

bool oauth_store_write(const char *path, const OAuthStore *s) {
    ArenaMark scratch = scratch_begin(NULL);
    Str p = str_from_cstr(path);
    usize slash = p.len;
    while (slash > 0 && p.ptr[slash - 1] != '/') slash--;
    bool ok = slash > 1 && os_private_dir(str_cstr(scratch.arena, str_sub(p, 0, slash - 1)), true);
    if (ok) {
        // Made empty and private first: os_write_file keeps the permissions it finds.
        int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        ok = fd >= 0 && fchmod(fd, 0600) == 0;
        if (fd >= 0) close(fd);
    }
    if (ok) {
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        put(&w, "resource", s->resource);
        put(&w, "token_endpoint", s->token_endpoint);
        put(&w, "client_id", s->client_id);
        put(&w, "client_secret", s->client_secret);
        put(&w, "redirect_uri", s->redirect_uri);
        put(&w, "access_token", s->token.access_token);
        put(&w, "refresh_token", s->token.refresh_token);
        put(&w, "scope", s->token.scope);
        json_key(&w, "expires_at_ms");
        json_write_int(&w, s->token.expires_at_ms);
        json_end_object(&w);
        ok = os_write_file(path, (Str){(const char *)out.items, out.len});
        crypto_wipe(out.items, out.len);
        array_free(&out);
    }
    scratch_end(scratch); // mutate: ignore (see oauth_pkce)
    return ok;
}

// --- signing in ---------------------------------------------------------------------------------

typedef enum Step {
    STEP_RESOURCE, // the protected resource's metadata
    STEP_SERVER,   // the authorization server's
    STEP_REGISTER,
    STEP_BROWSER,
    STEP_TOKEN,
    STEP_OVER,
} Step;

#define MAX_TRIES 6

struct OAuthFlow {
    OAuthState state;
    Step step;
    char error[400];
    void (*wake)(void *user);
    void *user;
    u32 timeout_ms;
    char endpoint[OAUTH_URL_MAX], resource[OAUTH_URL_MAX];
    char scope[1024];
    OAuthChallenge challenge;
    char client_id[512], client_secret[512];
    bool fixed_port;
    u16 port;
    OAuthStore previous;
    bool has_previous;
    // The addresses tried in turn for the step under way.
    char tries[MAX_TRIES][OAUTH_URL_MAX];
    u32 try_count, try_at;
    HttpCall *http;
    ByteBuf body;
    OAuthResource res;
    OAuthServer server;
    HttpServer *serve;
    char redirect[256];
    char verifier[44], state_token[44];
    char url[8192];
    u64 browser_since;
    OAuthStore result;
};

static void flow_fail(OAuthFlow *f, const char *fmt, const char *detail) {
    snprintf(f->error, sizeof f->error, fmt, detail ? detail : "");
    f->state = OAUTH_FAILED;
    f->step = STEP_OVER;
    http_free(f->http);
    f->http = NULL;
    http_serve_stop(f->serve);
    f->serve = NULL;
}

static void request(OAuthFlow *f, const char *method, Str url, Str body, const char *type) {
    HttpHeader headers[3];
    u32 n = 0;
    headers[n++] = (HttpHeader){S("Accept"), S("application/json")};
    if (type) headers[n++] = (HttpHeader){S("Content-Type"), str_from_cstr(type)};
    HttpRequest req = {.method = method,
                       .url = url,
                       .headers = headers,
                       .header_count = n,
                       .body = body,
                       .body_limit = OAUTH_DOC_MAX,
                       .idle_timeout_ms = f->timeout_ms};
    array_clear(&f->body);
    http_free(f->http);
    f->http = http_start(&req, f->wake, f->user);
}

static void set_tries(OAuthFlow *f, const Str *urls, u32 n) {
    f->try_count = 0;
    f->try_at = 0;
    for (u32 i = 0; i < n && f->try_count < MAX_TRIES; i++)
        if (oauth_url_allowed(urls[i])) copy(f->tries[f->try_count++], OAUTH_URL_MAX, urls[i]);
}

static void get_next(OAuthFlow *f) {
    request(f, "GET", str_from_cstr(f->tries[f->try_at]), S(""), NULL);
}

static void discover_server(OAuthFlow *f, Str issuer) {
    ArenaMark scratch = scratch_begin(NULL);
    Str urls[4];
    u32 n = oauth_server_metadata_urls(scratch.arena, issuer, urls, 4);
    set_tries(f, urls, n);
    scratch_end(scratch); // mutate: ignore (see oauth_pkce)
    if (!f->try_count) {
        flow_fail(f, "the authorization server's address cannot be used: %s",
                  f->res.authorization_server);
        return;
    }
    f->step = STEP_SERVER;
    get_next(f);
}

static u16 port_of(const char *redirect) {
    HttpUrl u;
    return redirect[0] && http_parse_url(str_from_cstr(redirect), &u) ? u.port : 0;
}

static void open_browser_step(OAuthFlow *f);

// The page the browser comes back to listens, then the client is registered if need be.
static void choose_client(OAuthFlow *f) {
    if (!f->server.s256) {
        flow_fail(f, "the authorization server does not offer PKCE with S256%s", "");
        return;
    }
    // With a client of its own, the last port is as good as any other.
    bool reuse = !f->client_id[0] && f->has_previous && // mutate: ignore (see above)
                 f->previous.client_id[0] && f->previous.redirect_uri[0];
    u16 want = f->port ? f->port : reuse ? port_of(f->previous.redirect_uri) : 0;
    f->serve = http_serve_start(want, f->wake, f->user);
    if (!f->serve && want && !f->fixed_port) {
        reuse = false; // that port is taken now: a new registration, on another
        f->serve = http_serve_start(0, f->wake, f->user);
    }
    if (!f->serve) {
        flow_fail(f, "no local port to come back to%s",
                  f->fixed_port ? " (oauth.callback_port is taken)" : "");
        return;
    }
    snprintf(f->redirect, sizeof f->redirect, "http://127.0.0.1:%u/callback",
             http_serve_port(f->serve));
    if (f->client_id[0]) {
        open_browser_step(f);
    } else if (reuse && !strcmp(f->redirect, f->previous.redirect_uri)) {
        snprintf(f->client_id, sizeof f->client_id, "%s", f->previous.client_id);
        snprintf(f->client_secret, sizeof f->client_secret, "%s", f->previous.client_secret);
        open_browser_step(f);
    } else if (f->server.registration_endpoint[0]) { // mutate: ignore (no address is 1 char)
        ByteBuf body = {0};
        oauth_registration_body(str_from_cstr(f->redirect), str_from_cstr(f->scope), &body);
        f->step = STEP_REGISTER;
        f->state = OAUTH_REGISTERING;
        request(f, "POST", str_from_cstr(f->server.registration_endpoint),
                (Str){(const char *)body.items, body.len}, "application/json");
        array_free(&body);
    } else {
        flow_fail(f,
                  "the authorization server registers no clients: give its client id as "
                  "\"oauth\": {\"client_id\": ...}%s",
                  "");
    }
}

static void open_browser_step(OAuthFlow *f) {
    if (!f->scope[0]) {
        // The scope the server asked for, else every scope the resource offers.
        snprintf(f->scope, sizeof f->scope, "%s",
                 f->challenge.scope[0] ? f->challenge.scope : f->res.scopes);
    }
    char challenge[44];
    oauth_pkce(f->verifier, challenge);
    u8 random[24];
    os_random(random, sizeof random);
    ArenaMark scratch = scratch_begin(NULL);
    copy(f->state_token, sizeof f->state_token,
         oauth_base64url(scratch.arena, random, sizeof random));
    OAuthRequestParams p = {.client_id = str_from_cstr(f->client_id),
                            .redirect_uri = str_from_cstr(f->redirect),
                            .scope = str_from_cstr(f->scope),
                            .state = str_from_cstr(f->state_token),
                            .challenge = str_from_cstr(challenge),
                            .resource = str_from_cstr(f->resource)};
    Str url = oauth_authorize_url(scratch.arena, &f->server, &p);
    if (url.len >= sizeof f->url) {
        scratch_end(scratch);
        flow_fail(f, "the authorization address is too long%s", "");
        return;
    }
    copy(f->url, sizeof f->url, url);
    scratch_end(scratch); // mutate: ignore (see oauth_pkce)
    f->step = STEP_BROWSER;
    f->state = OAUTH_BROWSER;
    f->browser_since = os_now_ns();
}

static void exchange(OAuthFlow *f, Str code) {
    ArenaMark scratch = scratch_begin(NULL);
    OAuthRequestParams p = {.client_id = str_from_cstr(f->client_id),
                            .client_secret = str_from_cstr(f->client_secret),
                            .redirect_uri = str_from_cstr(f->redirect),
                            .resource = str_from_cstr(f->resource)};
    Str body = oauth_code_body(scratch.arena, &p, code, str_from_cstr(f->verifier));
    f->step = STEP_TOKEN;
    f->state = OAUTH_EXCHANGING;
    request(f, "POST", str_from_cstr(f->server.token_endpoint), body,
            "application/x-www-form-urlencoded");
    crypto_wipe((char *)body.ptr, body.len);
    scratch_end(scratch);
}

static const char k_done_page[] =
    "<!doctype html><meta charset=utf-8><title>Wye</title>"
    "<body style=\"font:16px -apple-system,sans-serif;margin:4em\">"
    "<h1>Signed in</h1><p>You can close this tab and go back to Wye.</p>";
static const char k_failed_page[] = "<!doctype html><meta charset=utf-8><title>Wye</title>"
                                    "<body style=\"font:16px -apple-system,sans-serif;margin:4em\">"
                                    "<h1>Not signed in</h1><p>Go back to Wye to see why.</p>";

static void browser_step(OAuthFlow *f) {
    ArenaMark scratch = scratch_begin(NULL);
    HttpServeRequest *reqs;
    u32 n = http_serve_poll(f->serve, scratch.arena, &reqs);
    for (u32 i = 0; i < n && f->step == STEP_BROWSER; i++) {
        HttpServeRequest *r = &reqs[i];
        if (!str_eq(r->method, S("GET")) || !str_eq(r->path, S("/callback"))) {
            http_serve_respond(f->serve, r->client, 404, "text/plain", NULL, 0, S("not here\n"));
            continue;
        }
        Str state, code, error;
        bool has_state = http_form_value(r->query, "state", scratch.arena, &state);
        // An answer that is not to this sign-in's question is no answer.
        if (!has_state || state.len != strlen(f->state_token) ||
            !crypto_equal(state.ptr, f->state_token, state.len)) {
            http_serve_respond(f->serve, r->client, 400, "text/plain", NULL, 0,
                               S("this is not the sign-in Wye is waiting for\n"));
            continue;
        }
        if (http_form_value(r->query, "error", scratch.arena, &error)) {
            Str more = S("");
            http_form_value(r->query, "error_description", scratch.arena, &more);
            http_serve_respond(f->serve, r->client, 200, "text/html; charset=utf-8", NULL, 0,
                               S(k_failed_page));
            char why[300];
            snprintf(why, sizeof why, "%.*s%s%.*s", (int)MIN(error.len, 80), error.ptr,
                     more.len ? ": " : "", (int)MIN(more.len, 200), more.ptr);
            for (char *c = why; *c; c++)
                if ((u8)*c < ' ') *c = ' ';
            flow_fail(f, "the sign-in was refused: %s", why);
            break;
        }
        if (!http_form_value(r->query, "code", scratch.arena, &code) || !code.len ||
            code.len > 4096) {
            http_serve_respond(f->serve, r->client, 400, "text/plain", NULL, 0, S("no code\n"));
            continue;
        }
        http_serve_respond(f->serve, r->client, 200, "text/html; charset=utf-8", NULL, 0,
                           S(k_done_page));
        exchange(f, code);
    }
    scratch_end(scratch);
    bool late = os_now_ns() - f->browser_since > BROWSER_TIMEOUT_NS; // mutate: ignore (1 ns)
    if (f->step == STEP_BROWSER && late) flow_fail(f, "nobody signed in within ten minutes%s", "");
}

static void on_flow_body(void *user, Str bytes) {
    OAuthFlow *f = user;
    if (f->body.len + bytes.len <= OAUTH_DOC_MAX)
        array_append(&f->body, (const u8 *)bytes.ptr, bytes.len);
}

// The request of the step under way has ended: what it said moves the sign-in on.
static void answered(OAuthFlow *f) {
    int status = http_status(f->http);
    const char *failed = http_error(f->http);
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v =
        !failed ? json_parse(scratch.arena, (Str){(const char *)f->body.items, f->body.len}, NULL)
                : NULL;
    http_free(f->http);
    f->http = NULL;
    switch (f->step) {
    case STEP_RESOURCE:
        if (status == 200 && oauth_parse_resource(v, &f->res)) {
            discover_server(f, str_from_cstr(f->res.authorization_server));
        } else if (++f->try_at < f->try_count) {
            get_next(f);
        } else {
            // A server of an earlier version of the protocol: its own origin is the issuer.
            Str origin = str_from_cstr(f->endpoint);
            usize scheme = str_find(origin, S("://"));
            usize end = scheme == STR_NPOS ? origin.len : scheme + 3;
            // `<=` reads the terminator, neither '/' nor '?', and str_sub keeps to the length.
            while (end < origin.len && // mutate: ignore (see above)
                   origin.ptr[end] != '/' && origin.ptr[end] != '?')
                end++;
            copy(f->res.authorization_server, sizeof f->res.authorization_server,
                 str_sub(origin, 0, end));
            discover_server(f, str_sub(origin, 0, end));
        }
        break;
    case STEP_SERVER:
        if (status == 200 && oauth_parse_server(v, &f->server)) {
            choose_client(f);
        } else if (++f->try_at < f->try_count) {
            get_next(f);
        } else {
            flow_fail(f, "the authorization server's metadata cannot be found at %s",
                      f->res.authorization_server);
        }
        break;
    case STEP_REGISTER: {
        OAuthClient client;
        if ((status == 200 || status == 201) && oauth_parse_client(v, &client)) {
            snprintf(f->client_id, sizeof f->client_id, "%s", client.client_id);
            snprintf(f->client_secret, sizeof f->client_secret, "%s", client.client_secret);
            open_browser_step(f);
        } else {
            char why[200];
            snprintf(
                why, sizeof why, "%d %.*s", status,
                (int)MIN(json_str(json_get(v, "error_description"),
                                  json_str(json_get(v, "error"), S("")))
                             .len,
                         150),
                json_str(json_get(v, "error_description"), json_str(json_get(v, "error"), S("")))
                    .ptr);
            flow_fail(f,
                      failed ? "the registration failed: %s"
                             : "the server refused to register Wye: %s",
                      failed ? failed : why);
        }
        break;
    }
    case STEP_TOKEN: {
        char why[400];
        OAuthToken token;
        if (!failed && oauth_parse_token(v, os_wall_ms(), &token, why, sizeof why)) {
            OAuthStore *s = &f->result;
            copy(s->resource, sizeof s->resource, str_from_cstr(f->resource));
            // A renewal has neither of its own. No address is one character long, so `[1]`
            // for `[0]` changes nothing.
            bool discovered = f->server.token_endpoint[0]; // mutate: ignore (see above)
            bool listened = f->redirect[0];                // mutate: ignore (see above)
            copy(s->token_endpoint, sizeof s->token_endpoint,
                 str_from_cstr(discovered ? f->server.token_endpoint : f->previous.token_endpoint));
            copy(s->client_id, sizeof s->client_id, str_from_cstr(f->client_id));
            copy(s->client_secret, sizeof s->client_secret, str_from_cstr(f->client_secret));
            copy(s->redirect_uri, sizeof s->redirect_uri,
                 str_from_cstr(listened ? f->redirect : f->previous.redirect_uri));
            // A renewal that gives no new refresh token leaves the old one in force.
            if (!token.refresh_token[0])
                snprintf(token.refresh_token, sizeof token.refresh_token, "%s",
                         f->previous.token.refresh_token);
            s->token = token;
            f->state = OAUTH_DONE;
            f->step = STEP_OVER;
            http_serve_stop(f->serve);
            f->serve = NULL;
        } else {
            flow_fail(f, "no token: %s", failed ? failed : why[0] ? why : "the answer holds none");
        }
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
}

OAuthState oauth_flow_poll(OAuthFlow *f) {
    if (f->step == STEP_BROWSER) browser_step(f);
    if (f->http && !http_poll(f->http, on_flow_body, f)) answered(f);
    return f->state;
}

OAuthFlow *oauth_flow_start(const OAuthFlowConfig *cfg, void (*wake)(void *user), void *user) {
    OAuthFlow *f = calloc(1, sizeof *f);
    ASSERT(f);
    f->wake = wake;
    f->user = user;
    f->timeout_ms = cfg->timeout_ms ? cfg->timeout_ms : 30000;
    f->challenge = cfg->challenge;
    copy(f->endpoint, sizeof f->endpoint, cfg->endpoint);
    copy(f->client_id, sizeof f->client_id, cfg->client_id);
    copy(f->client_secret, sizeof f->client_secret, cfg->client_secret);
    copy(f->scope, sizeof f->scope, cfg->scope);
    f->port = cfg->callback_port;
    f->fixed_port = cfg->callback_port != 0;
    if (cfg->previous) {
        f->previous = *cfg->previous;
        f->has_previous = true;
    }
    ArenaMark scratch = scratch_begin(NULL);
    copy(f->resource, sizeof f->resource, oauth_canonical_resource(scratch.arena, cfg->endpoint));
    Str urls[4];
    u32 n = oauth_resource_metadata_urls(scratch.arena, cfg->endpoint,
                                         str_from_cstr(cfg->challenge.resource_metadata), urls,
                                         4); // mutate: ignore (there are at most 3 addresses)
    set_tries(f, urls, n);
    scratch_end(scratch);
    f->state = OAUTH_DISCOVERING;
    f->step = STEP_RESOURCE;
    if (!f->resource[0] || !f->try_count) // mutate: ignore (no address is 1 char)
        flow_fail(f, "the server's address cannot be signed in to%s", "");
    else
        get_next(f);
    return f;
}

OAuthFlow *oauth_refresh_start(const OAuthStore *store, void (*wake)(void *user), void *user) {
    OAuthFlow *f = calloc(1, sizeof *f);
    ASSERT(f);
    f->wake = wake;
    f->user = user;
    f->timeout_ms = 30000; // mutate: ignore (a millisecond more changes nothing)
    f->previous = *store;
    f->has_previous = true;
    copy(f->resource, sizeof f->resource, str_from_cstr(store->resource));
    copy(f->client_id, sizeof f->client_id, str_from_cstr(store->client_id));
    copy(f->client_secret, sizeof f->client_secret, str_from_cstr(store->client_secret));
    f->state = OAUTH_EXCHANGING;
    f->step = STEP_TOKEN;
    if (!store->token.refresh_token[0] ||
        !oauth_url_allowed(str_from_cstr(store->token_endpoint))) {
        flow_fail(f, "nothing to renew the token with%s", "");
        return f;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str body = oauth_refresh_body(
        scratch.arena, str_from_cstr(store->client_id), str_from_cstr(store->client_secret),
        str_from_cstr(store->token.refresh_token), str_from_cstr(store->resource));
    request(f, "POST", str_from_cstr(store->token_endpoint), body,
            "application/x-www-form-urlencoded");
    crypto_wipe((char *)body.ptr, body.len);
    scratch_end(scratch);
    return f;
}

const char *oauth_flow_url(const OAuthFlow *f) {
    return f->state == OAUTH_BROWSER ? f->url : "";
}

const char *oauth_flow_error(const OAuthFlow *f) {
    return f->error;
}

const OAuthStore *oauth_flow_result(const OAuthFlow *f) {
    return f->state == OAUTH_DONE ? &f->result : NULL;
}

void oauth_flow_free(OAuthFlow *f) {
    if (!f) return;
    http_free(f->http);
    http_serve_stop(f->serve);
    array_free(&f->body);
    crypto_wipe(f, sizeof *f);
    free(f); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}
