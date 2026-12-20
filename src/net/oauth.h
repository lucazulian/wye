// net/oauth: signing in to a service that protects itself with OAuth 2.1, as the Model Context
// Protocol's authorization asks of a client that is an application on the person's computer.
// Headless.
//
// The service answers 401 with a WWW-Authenticate header. From there (oauth_flow_start):
//   1. its Protected Resource Metadata (RFC 9728) names its authorization server;
//   2. that server's metadata (RFC 8414, or OpenID Connect's) names its endpoints;
//   3. Wye registers itself as a client (RFC 7591), unless the person gave a client id;
//   4. the person's browser opens the authorization page, with PKCE (S256), a state and the
//      resource (RFC 8707); the server sends the browser back to a page this module serves on
//      127.0.0.1, with a code;
//   5. the code becomes an access token, and usually a refresh token.
// A token that has expired is renewed with its refresh token (oauth_refresh_start) without
// the browser.
//
// Every endpoint must be https://, except on this computer (localhost, 127.0.0.1, ::1). What
// the servers answer is hostile input: every document is bounded and every field checked.
#ifndef WYE_NET_OAUTH_H
#define WYE_NET_OAUTH_H

#include "net/http.h"

#include "base/arena.h"
#include "base/json.h"

#define OAUTH_DOC_MAX KB(256) // a metadata document or a token answer
#define OAUTH_URL_MAX 2048

// What a 401 or a 403 said in WWW-Authenticate, for its Bearer scheme; empty fields when absent.
typedef struct OAuthChallenge {
    char resource_metadata[OAUTH_URL_MAX];
    char scope[1024];
    char error[64]; // "invalid_token", "insufficient_scope"...
} OAuthChallenge;

// False when the header has no Bearer challenge.
bool oauth_parse_challenge(Str header, OAuthChallenge *out);

// The resource a token is asked for: the address of the MCP endpoint with its scheme and host
// in lowercase, without a fragment, a query or a trailing "/".
Str oauth_canonical_resource(Arena *arena, Str url);
// Whether an address may be an endpoint: https://, or http:// to this computer.
bool oauth_url_allowed(Str url);

// Where the Protected Resource Metadata may be, in the order to try: the address the challenge
// named, else /.well-known/oauth-protected-resource with the endpoint's path, then without.
u32 oauth_resource_metadata_urls(Arena *arena, Str endpoint, Str named, Str *out, u32 cap);
// Where an authorization server's metadata may be, in the order to try (RFC 8414 first, then
// OpenID Connect, with the issuer's path inserted, then appended).
u32 oauth_server_metadata_urls(Arena *arena, Str issuer, Str *out, u32 cap);

typedef struct OAuthResource {
    char authorization_server[OAUTH_URL_MAX]; // the first one named
    char scopes[1024];                        // scopes_supported, apart by spaces
} OAuthResource;
bool oauth_parse_resource(const JsonValue *v, OAuthResource *out);

typedef struct OAuthServer {
    char issuer[OAUTH_URL_MAX];
    char authorization_endpoint[OAUTH_URL_MAX];
    char token_endpoint[OAUTH_URL_MAX];
    char registration_endpoint[OAUTH_URL_MAX]; // "" when it registers nobody itself
    bool s256;                                 // code_challenge_methods_supported has "S256"
} OAuthServer;
// False when an endpoint is missing or not allowed (oauth_url_allowed).
bool oauth_parse_server(const JsonValue *v, OAuthServer *out);

// The body of a dynamic client registration (RFC 7591): a public client, with this redirect.
void oauth_registration_body(Str redirect_uri, Str scope, ByteBuf *out);
typedef struct OAuthClient {
    char client_id[512];
    char client_secret[512]; // "" for a public client
} OAuthClient;
bool oauth_parse_client(const JsonValue *v, OAuthClient *out);

// A PKCE pair: a verifier of 43 characters and its S256 challenge, both base64url.
void oauth_pkce(char verifier[44], char challenge[44]);
// The challenge of a given verifier.
void oauth_pkce_challenge(Str verifier, char challenge[44]);
// Bytes as base64url without padding, in arena.
Str oauth_base64url(Arena *arena, const u8 *bytes, usize len);

typedef struct OAuthRequestParams {
    Str client_id, client_secret, redirect_uri, scope, state, challenge, resource;
} OAuthRequestParams;
// The address the browser opens.
Str oauth_authorize_url(Arena *arena, const OAuthServer *server, const OAuthRequestParams *p);
// The form bodies of the token requests.
Str oauth_code_body(Arena *arena, const OAuthRequestParams *p, Str code, Str verifier);
Str oauth_refresh_body(Arena *arena, Str client_id, Str client_secret, Str refresh_token,
                       Str resource);

typedef struct OAuthToken {
    char access_token[8192];
    char refresh_token[8192];
    char scope[1024];
    i64 expires_at_ms; // 0: not said
} OAuthToken;
// A token answer, at now_ms. False when it holds no access token or is an error (then `error`
// gets what the server said, when it said).
bool oauth_parse_token(const JsonValue *v, i64 now_ms, OAuthToken *out, char *error,
                       usize error_cap);

// What is kept of a sign-in, in a file of this user alone, to sign in again without the
// browser and to renew the token.
typedef struct OAuthStore {
    char resource[OAUTH_URL_MAX];
    char token_endpoint[OAUTH_URL_MAX];
    char client_id[512];
    char client_secret[512];
    char redirect_uri[256]; // what the client was registered with
    OAuthToken token;
} OAuthStore;
bool oauth_store_read(const char *path, OAuthStore *out);
// Writes it readable by this user alone; the folder is made, private, when missing.
bool oauth_store_write(const char *path, const OAuthStore *s);
// The file for an endpoint, in dir: a name made from the canonical resource.
Str oauth_store_path(Arena *arena, const char *dir, Str resource);

// --- signing in ---------------------------------------------------------------------------------

typedef struct OAuthFlowConfig {
    Str endpoint; // the protected address (the MCP endpoint)
    OAuthChallenge challenge;
    Str client_id;     // given by the person; empty: register
    Str client_secret; // with it, when that client has one
    Str scope;         // asked by the person; empty: what the challenge or the metadata says
    u16 callback_port; // 0: any free one, or the one an earlier registration used
    const OAuthStore *previous; // a sign-in kept from before, may be NULL: its client is reused
    u32 timeout_ms;             // for each request; 0: 30 s
} OAuthFlowConfig;

typedef enum OAuthState {
    OAUTH_DISCOVERING,
    OAUTH_REGISTERING,
    OAUTH_BROWSER, // the authorization page is to be opened (oauth_flow_url) and is waited for
    OAUTH_EXCHANGING,
    OAUTH_DONE,
    OAUTH_FAILED,
} OAuthState;

typedef struct OAuthFlow OAuthFlow;

// `wake` is called from other threads when there is something to poll.
OAuthFlow *oauth_flow_start(const OAuthFlowConfig *cfg, void (*wake)(void *user), void *user);
// Main thread.
OAuthState oauth_flow_poll(OAuthFlow *f);
// In OAUTH_BROWSER: the address to open. "" otherwise.
const char *oauth_flow_url(const OAuthFlow *f);
const char *oauth_flow_error(const OAuthFlow *f);
// Once OAUTH_DONE: what to keep.
const OAuthStore *oauth_flow_result(const OAuthFlow *f);
void oauth_flow_free(OAuthFlow *f);

// Renews a token with its refresh token: OAUTH_EXCHANGING, then OAUTH_DONE or OAUTH_FAILED.
OAuthFlow *oauth_refresh_start(const OAuthStore *store, void (*wake)(void *user), void *user);

#endif
