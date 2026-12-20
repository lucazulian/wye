// What an OAuth authorization server, a protected resource and their pages can send
// (net/oauth), from arbitrary bytes: a WWW-Authenticate header, the metadata documents, a
// registration and a token answer, and a sign-in file read back. Reading never crashes; every
// field kept is terminated within its buffer; an endpoint kept is one that may be used
// (oauth_url_allowed); the addresses derived from an endpoint are of the same origin.
#include "net/oauth.h"

#include <string.h>

static void check_field(const char *s, usize cap) {
    ASSERT(memchr(s, 0, cap) != NULL);
}

static void check_allowed(const char *url, usize cap) {
    check_field(url, cap);
    if (url[0]) ASSERT(oauth_url_allowed(str_from_cstr(url)));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str in = {(const char *)data, size};
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;

    OAuthChallenge c;
    if (oauth_parse_challenge(in, &c)) {
        check_field(c.resource_metadata, sizeof c.resource_metadata);
        check_field(c.scope, sizeof c.scope);
        check_field(c.error, sizeof c.error);
    }

    // The input as an address.
    if (size < OAUTH_URL_MAX) {
        Str canon = oauth_canonical_resource(a, in);
        ASSERT(!memchr(canon.ptr, '#', canon.len));
        ASSERT(!canon.len || canon.ptr[canon.len - 1] != '/');
        Str urls[4];
        u32 n = oauth_resource_metadata_urls(a, in, S(""), urls, 4);
        ASSERT(n <= 4);
        n = oauth_server_metadata_urls(a, in, urls, 4);
        ASSERT(n <= 4);
        oauth_url_allowed(in);
    }

    const JsonValue *v = json_parse(a, in, NULL);
    OAuthResource r;
    if (oauth_parse_resource(v, &r)) {
        check_allowed(r.authorization_server, sizeof r.authorization_server);
        ASSERT(r.authorization_server[0]);
        check_field(r.scopes, sizeof r.scopes);
    }
    OAuthServer s;
    if (oauth_parse_server(v, &s)) {
        ASSERT(s.authorization_endpoint[0] && s.token_endpoint[0]);
        check_allowed(s.authorization_endpoint, sizeof s.authorization_endpoint);
        check_allowed(s.token_endpoint, sizeof s.token_endpoint);
        check_allowed(s.registration_endpoint, sizeof s.registration_endpoint);
        // The authorization page built on it keeps its address.
        OAuthRequestParams p = {.client_id = S("c"),
                                .redirect_uri = S("http://127.0.0.1:1/cb"),
                                .state = S("s"),
                                .challenge = S("x"),
                                .resource = S("r")};
        Str url = oauth_authorize_url(a, &s, &p);
        ASSERT(str_starts_with(url, str_from_cstr(s.authorization_endpoint)));
    }
    OAuthClient cl;
    if (oauth_parse_client(v, &cl)) {
        ASSERT(cl.client_id[0]);
        check_field(cl.client_secret, sizeof cl.client_secret);
    }
    OAuthToken t;
    char error[256];
    if (oauth_parse_token(v, 1000, &t, error, sizeof error)) {
        ASSERT(t.access_token[0]);
        check_field(t.refresh_token, sizeof t.refresh_token);
        check_field(t.scope, sizeof t.scope);
    } else {
        check_field(error, sizeof error);
    }
    scratch_end(scratch);
    return 0;
}
