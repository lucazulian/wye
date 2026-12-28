// browser/search: a search of the web through a service the person chose. Headless. Its names
// begin with web_search_: search_ is the text search's (text/search.h).
//
// There is no search service that needs no account and lets programs in, so there is no
// default. One format is read here, because it is open and can be run on one's own machine: a
// SearXNG instance's JSON answer (GET <base>/search?q=...&format=json). Any other service is a
// WebSearchProvider, which an extension brings (ext/extension.h): two pure functions, one that
// writes the path of the request for a query and one that reads the results out of the answer.
// The provider never touches the network: the request is made here, over https, to the one
// host the provider names and nowhere else (a redirect is not followed), with the key taken
// from the environment variable it names and sent as the header it names.
//
// What comes back is hostile input: the body is bounded, at most WEB_SEARCH_COUNT_MAX results are
// kept, each field is cut at WEB_SEARCH_FIELD_MAX and made one line of valid UTF-8, and a result
// whose address is not http:// or https:// is dropped.
#ifndef WYE_BROWSER_SEARCH_H
#define WYE_BROWSER_SEARCH_H

#include "base/arena.h"
#include "base/str.h"

#define WEB_SEARCH_COUNT_MAX 20
#define WEB_SEARCH_COUNT_DEFAULT 8
#define WEB_SEARCH_FIELD_MAX KB(2) // bytes of a title, an address or an extract
#define WEB_SEARCH_QUERY_MAX 1000  // bytes of a query
#define WEB_SEARCH_BODY_MAX MB(2)  // bytes of an answer
#define WEB_SEARCH_PATH_MAX 4000   // bytes of the path a provider writes
#define WEB_SEARCH_PROVIDERS_MAX 16

typedef struct WebSearchResult {
    Str title, url, extract;
} WebSearchResult;

// A service an extension brings.
typedef struct WebSearchProvider {
    char id[32];
    char title[64];
    char host[256];      // the only host its request goes to; "host" or "host:port"
    char key_header[64]; // the header its key is sent as; empty: it needs none
    char key_env[64];    // the environment variable the key is read from
    bool plain;          // http rather than https: a stand-in on this machine, in tests
    void *user;
    // Both are given the provider itself, and are called on the thread that starts and polls
    // the search.
    // The path and query string of the request for a query, from '/'. False, with why.
    bool (*request)(const struct WebSearchProvider *p, Str query, u32 count, Arena *arena,
                    Str *path, Str *error);
    // The results in the answer's body, as the service gave them. False, with why.
    bool (*results)(const struct WebSearchProvider *p, Str body, Arena *arena,
                    WebSearchResult **out, u32 *count, Str *error);
} WebSearchProvider;

// What the person chose (ai.web.search, ai.web.search_url) and what the extensions bring.
typedef struct WebSearchConfig {
    char service[32]; // "none", "searxng", or a provider's id
    char url[512];    // where a SearXNG instance is
    WebSearchProvider providers[WEB_SEARCH_PROVIDERS_MAX];
    u32 provider_count;
} WebSearchConfig;

// Whether a search can be made at all: a service is chosen and it is there. *why (may be NULL)
// says what is missing otherwise; "" when no service is chosen.
bool web_search_offered(const WebSearchConfig *c, const char **why);

// The count a call asks for, within 1..WEB_SEARCH_COUNT_MAX.
u32 web_search_count(i64 asked);
// Text made safe to put in a query string: everything but unreserved characters as %XX.
Str web_search_escape(Arena *arena, Str text);
// The address of a search on a SearXNG instance at `base`. False when base is no address.
bool web_search_searxng_url(Arena *arena, Str base, Str query, Str *url);
// The results of a SearXNG answer, as it gave them. False, with why, when it is not one.
bool web_search_searxng_results(Arena *arena, Str body, WebSearchResult **out, u32 *count,
                                Str *error);
// What is kept of a service's results: the first `max` (WEB_SEARCH_COUNT_MAX at most) that have
// an http:// or https:// address, each field one line of valid UTF-8 within WEB_SEARCH_FIELD_MAX.
u32 web_search_clean(Arena *arena, const WebSearchResult *in, u32 count, u32 max,
                     WebSearchResult **out);
// The results as a model reads them, numbered, or a line that says there are none.
Str web_search_text(Arena *arena, Str query, const WebSearchResult *results, u32 count);

typedef struct WebSearch WebSearch;

// Starts a search. Never NULL: one that cannot be made fails at the first poll. `wake` (may be
// NULL) is called from another thread when there is something to poll for.
WebSearch *web_search_start(const WebSearchConfig *c, Str query, u32 count,
                            void (*wake)(void *user), void *user);
// False once it is over.
bool web_search_poll(WebSearch *s);
// Once over: NULL and the results as text (web_search_text), or why there are none. Both last
// until web_search_free. *service (may be NULL) gets the name of who answered.
const char *web_search_result(WebSearch *s, Str *text, Str *service);
void web_search_free(WebSearch *s);

#endif
