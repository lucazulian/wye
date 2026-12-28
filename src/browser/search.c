#include "browser/search.h"

#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"
#include "net/http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const WebSearchProvider *provider_of(const WebSearchConfig *c) {
    for (u32 i = 0; i < c->provider_count; i++)
        if (!strcmp(c->providers[i].id, c->service)) return &c->providers[i];
    return NULL;
}

bool web_search_offered(const WebSearchConfig *c, const char **why) {
    const char *unused;
    if (!why) why = &unused;
    *why = "";
    if (!c || !c->service[0] || !strcmp(c->service, "none")) return false;
    if (!strcmp(c->service, "searxng")) {
        HttpUrl url;
        *why = "ai.web.search_url has to be the address of a SearXNG instance";
        return http_parse_url(str_from_cstr(c->url), &url);
    }
    *why = "ai.web.search names a search service no extension brings";
    return provider_of(c) != NULL;
}

u32 web_search_count(i64 asked) {
    return (u32)CLAMP(asked, 1, WEB_SEARCH_COUNT_MAX);
}

Str web_search_escape(Arena *arena, Str text) {
    static const char k_hex[] = "0123456789ABCDEF";
    char *out = arena_alloc_n(arena, char, text.len * 3 + 1); // mutate: ignore (room to spare)
    usize len = 0;
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '_' || c == '.' || c == '~';
        if (plain) {
            out[len++] = (char)c;
        } else {
            out[len++] = '%';
            out[len++] = k_hex[c >> 4];
            out[len++] = k_hex[c & 15];
        }
    }
    return (Str){out, len};
}

bool web_search_searxng_url(Arena *arena, Str base, Str query, Str *url) {
    HttpUrl parsed;
    base = str_trim(base);
    while (base.len && base.ptr[base.len - 1] == '/') base.len--;
    // An instance is named by where it is, not by a search already made there.
    if (str_find_char(base, '?') != STR_NPOS || str_find_char(base, '#') != STR_NPOS) return false;
    Str escaped = web_search_escape(arena, query);
    *url = str_fmt(arena, "%.*s/search?q=%.*s&format=json", STR_ARG(base), STR_ARG(escaped));
    return http_parse_url(*url, &parsed);
}

bool web_search_searxng_results(Arena *arena, Str body, WebSearchResult **out, u32 *count,
                                Str *error) {
    *count = 0;
    *out = NULL;
    Str why = S("");
    const JsonValue *root = json_parse(arena, body, &why);
    const JsonValue *list = json_get(root, "results");
    if (!root || root->type != JSON_OBJECT || !list || list->type != JSON_ARRAY) {
        *error = S("the answer is not a SearXNG result in JSON");
        if (!root) *error = str_fmt(arena, "%.*s: %.*s", STR_ARG(*error), STR_ARG(why));
        return false;
    }
    *out = arena_alloc_n(arena, WebSearchResult, list->item_count + 1); // mutate: ignore (room)
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *r = list->items[i];
        if (r->type != JSON_OBJECT) continue;
        (*out)[(*count)++] = (WebSearchResult){json_str(json_get(r, "title"), S("")),
                                               json_str(json_get(r, "url"), S("")),
                                               json_str(json_get(r, "content"), S(""))};
    }
    return true;
}

// One line of valid UTF-8, at most WEB_SEARCH_FIELD_MAX bytes: line breaks and control characters
// become spaces, runs of spaces one, the ends trimmed.
static Str clean_field(Arena *arena, Str s) {
    s = utf8_sanitize(arena, str_sub(s, 0, 4 * (usize)WEB_SEARCH_FIELD_MAX));
    char *out = arena_alloc_n(arena, char, s.len + 1); // mutate: ignore (as above)
    usize len = 0;
    for (usize i = 0; i < s.len; i++) { // mutate: ignore (after it: a terminator, trimmed)
        bool blank = (u8)s.ptr[i] <= ' ' || s.ptr[i] == 0x7f;
        if (blank && (!len || out[len - 1] == ' ')) continue;
        out[len++] = blank ? ' ' : s.ptr[i];
    }
    while (len && out[len - 1] == ' ') len--;
    Str cut = {out, MIN(len, (usize)WEB_SEARCH_FIELD_MAX)};
    cut.len = utf8_valid_prefix(cut);
    return cut;
}

static bool web_address(Str url) {
    HttpUrl parsed;
    return http_parse_url(url, &parsed);
}

u32 web_search_clean(Arena *arena, const WebSearchResult *in, u32 count, u32 max,
                     WebSearchResult **out) {
    max = MIN(max, WEB_SEARCH_COUNT_MAX);
    *out = arena_alloc_n(arena, WebSearchResult, max + 1); // mutate: ignore (as above)
    u32 n = 0;
    for (u32 i = 0; i < count && n < max; i++) {
        WebSearchResult r = {clean_field(arena, in[i].title), clean_field(arena, in[i].url),
                             clean_field(arena, in[i].extract)};
        // An address that was cut is not the result's any more.
        if (in[i].url.len > WEB_SEARCH_FIELD_MAX || !web_address(r.url)) continue;
        (*out)[n++] = r;
    }
    return n;
}

Str web_search_text(Arena *arena, Str query, const WebSearchResult *results, u32 count) {
    Str shown = clean_field(arena, str_sub(query, 0, 200));
    if (!count) return str_fmt(arena, "No results for \"%.*s\".", STR_ARG(shown));
    Str out = str_fmt(arena, "Results for \"%.*s\":", STR_ARG(shown));
    for (u32 i = 0; i < count; i++) {
        const WebSearchResult *r = &results[i];
        Str title = r->title.len ? r->title : S("(no title)");
        out = str_fmt(arena, "%.*s\n\n%u. %.*s\n   %.*s%s%.*s", STR_ARG(out), i + 1, STR_ARG(title),
                      STR_ARG(r->url), r->extract.len ? "\n   " : "", STR_ARG(r->extract));
    }
    return out;
}

// --- a search under way ---------------------------------------------------------------------

struct WebSearch {
    // A copy: the list it came from may be made again while the search is under way.
    WebSearchProvider provider;
    bool searxng;
    Arena *arena;
    Str query;
    u32 count;
    HttpCall *call;
    ByteBuf body;
    bool over, too_long;
    const char *error;
    Str text, service;
};

static void fail(WebSearch *s, Str why) {
    s->error = str_cstr(s->arena, why);
    s->over = true;
}

WebSearch *web_search_start(const WebSearchConfig *c, Str query, u32 count,
                            void (*wake)(void *user), void *user) {
    WebSearch *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->arena = arena_new(0); // mutate: ignore (the size of its first block)
    s->query = str_dup(s->arena, str_trim(query));
    s->count = web_search_count(count);
    const char *why = NULL;
    if (!web_search_offered(c, &why)) {
        fail(s, str_from_cstr(why[0] ? why : "no search service is configured (ai.web.search)"));
        return s;
    }
    if (!s->query.len || s->query.len > WEB_SEARCH_QUERY_MAX || !utf8_valid(s->query) ||
        memchr(s->query.ptr, 0, s->query.len)) {
        fail(s, str_fmt(s->arena, "query has to be text, at most %d bytes", WEB_SEARCH_QUERY_MAX));
        return s;
    }
    s->searxng = !provider_of(c);
    if (!s->searxng) s->provider = *provider_of(c);
    HttpHeader headers[2] = {{S("Accept"), S("application/json")}};
    u32 header_count = 1;
    Str url = S(""), error = S("");
    if (s->searxng) {
        s->service = S("SearXNG");
        web_search_searxng_url(s->arena, str_from_cstr(c->url), s->query, &url);
    } else {
        const WebSearchProvider *p = &s->provider;
        s->service = str_dup(s->arena, str_from_cstr(p->title[0] ? p->title : p->id));
        Str path = S("");
        if (p->key_header[0]) {
            // From the environment alone: a key is never read from a file.
            const char *key = getenv(p->key_env);
            if (!key || !key[0]) {
                fail(s, str_fmt(s->arena,
                                "%.*s needs a key: the environment variable %s is not set. Tell "
                                "the person; do not look for the key yourself.",
                                STR_ARG(s->service), p->key_env));
                return s;
            }
            headers[header_count++] =
                (HttpHeader){str_from_cstr(p->key_header), str_from_cstr(key)};
        }
        if (!p->request || !p->request(p, s->query, s->count, s->arena, &path, &error)) {
            fail(s, str_fmt(s->arena, "%.*s could not write its request: %.*s", STR_ARG(s->service),
                            STR_ARG(error)));
            return s;
        }
        // The path is the extension's, the host is not: whatever it wrote goes to that host.
        if (!path.len || path.ptr[0] != '/' || path.len > WEB_SEARCH_PATH_MAX ||
            str_starts_with(path, S("//"))) {
            fail(s, str_fmt(s->arena, "%.*s wrote a request that is no path", STR_ARG(s->service)));
            return s;
        }
        url = str_fmt(s->arena, "%s://%s%.*s", p->plain ? "http" : "https", p->host, STR_ARG(path));
    }
    HttpRequest req = {.method = "GET",
                       .url = url,
                       .headers = headers,
                       .header_count = header_count,
                       .body_limit = WEB_SEARCH_BODY_MAX,
                       .idle_timeout_ms = 30000}; // mutate: ignore (how long, not whether)
    s->call = http_start(&req, wake, user);
    return s;
}

static void on_body(void *user, Str bytes) {
    WebSearch *s = user;
    array_append(&s->body, (const u8 *)bytes.ptr, bytes.len);
}

static void answered(WebSearch *s) {
    const char *error = http_error(s->call);
    int status = http_status(s->call);
    Str body = {(const char *)s->body.items, s->body.len}, why = S("");
    WebSearchResult *raw = NULL, *kept = NULL;
    u32 count = 0; // mutate: ignore (a service that answers sets it)
    s->over = true;
    if (error) {
        fail(s, str_fmt(s->arena, "%.*s: %s", STR_ARG(s->service), error));
    } else if (status / 100 != 2) {
        // What the service said with it may hold the key it was sent: only the status is told.
        fail(s, str_fmt(s->arena, "%.*s answered %d", STR_ARG(s->service), status));
    } else if (s->searxng
                   ? !web_search_searxng_results(s->arena, body, &raw, &count, &why)
                   : !s->provider.results ||
                         !s->provider.results(&s->provider, body, s->arena, &raw, &count, &why)) {
        fail(s,
             str_fmt(s->arena, "%.*s: %.*s", STR_ARG(s->service), STR_ARG(str_sub(why, 0, 300))));
    } else {
        u32 n = web_search_clean(s->arena, raw, count, s->count, &kept);
        s->text = web_search_text(s->arena, s->query, kept, n);
    }
    http_free(s->call); // mutate: ignore (a leak, which no test on macOS sees)
    s->call = NULL;
}

bool web_search_poll(WebSearch *s) {
    if (!s->over && !http_poll(s->call, on_body, s)) answered(s);
    return !s->over;
}

const char *web_search_result(WebSearch *s, Str *text, Str *service) {
    *text = s->text;
    if (service) *service = s->service;
    return s->error;
}

void web_search_free(WebSearch *s) {
    if (!s) return;
    http_free(s->call);   // mutate: ignore (a leak, which no test on macOS sees)
    array_free(&s->body); // mutate: ignore (the same)
    arena_free(s->arena); // mutate: ignore (the same)
    free(s);              // mutate: ignore (the same)
}
