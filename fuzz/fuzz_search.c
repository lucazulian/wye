// A search service's answer, on arbitrary bytes:
//  - read as a SearXNG answer it gives results or a reason, never both;
//  - whatever results are made of the input, what is kept of them is at most 20, each field
//    one line of valid UTF-8 within its bound, each address one of the web;
//  - the text made of them holds no line break inside a field;
//  - the input as a query escapes to unreserved bytes and "%XX" alone, and the address of a
//    search made of it is one address, whose query string holds the escaped input whole.
#include "base/utf8.h"
#include "browser/search.h"
#include "net/http.h"

#include <string.h>

static void check_kept(Arena *a, const WebSearchResult *raw, u32 count, u32 max) {
    WebSearchResult *kept;
    u32 n = web_search_clean(a, raw, count, max, &kept);
    ASSERT(n <= count && n <= max && n <= WEB_SEARCH_COUNT_MAX);
    for (u32 i = 0; i < n; i++) {
        const Str fields[] = {kept[i].title, kept[i].url, kept[i].extract};
        for (u32 k = 0; k < 3; k++) {
            ASSERT(fields[k].len <= WEB_SEARCH_FIELD_MAX && utf8_valid(fields[k]));
            for (usize b = 0; b < fields[k].len; b++)
                ASSERT((u8)fields[k].ptr[b] >= 0x20 && fields[k].ptr[b] != 0x7f);
        }
        HttpUrl url;
        ASSERT(http_parse_url(kept[i].url, &url));
    }
    Str text = web_search_text(a, S("q"), kept, n);
    // A header line, then a blank line and two or three lines for each result.
    u32 lines = 0;
    for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
    ASSERT(n ? lines >= 3 * n - 1 + 1 && lines <= 4 * n : lines == 0);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});

    WebSearchResult *raw = NULL;
    u32 count = 0;
    Str error = S("");
    if (web_search_searxng_results(a, in, &raw, &count, &error)) {
        ASSERT(!error.len && raw);
        check_kept(a, raw, count, size ? data[0] % 24 : 8);
    } else {
        ASSERT(error.len && !count);
    }

    // The input cut into fields at its line breaks, as results of a provider.
    WebSearchResult made[40];
    u32 n = 0;
    Str rest = in;
    while (rest.len && n < ARRAY_LEN(made)) {
        Str field[3];
        for (u32 k = 0; k < 3; k++) {
            usize cut = MIN(str_find_char(rest, '\n'), rest.len);
            field[k] = str_sub(rest, 0, cut);
            rest = str_sub(rest, MIN(cut + 1, rest.len), rest.len);
        }
        // Often enough an address of the web: random bytes seldom begin with a scheme.
        if (field[1].len && (u8)field[1].ptr[0] % 2)
            field[1] = str_fmt(a, "https://%.*s", STR_ARG(field[1]));
        made[n++] = (WebSearchResult){field[0], field[1], field[2]};
    }
    check_kept(a, made, n, size > 1 ? data[1] % 24 : 20);

    Str query = str_sub(in, 0, MIN(in.len, WEB_SEARCH_QUERY_MAX));
    Str escaped = web_search_escape(a, query);
    ASSERT(escaped.len <= 3 * query.len);
    for (usize i = 0; i < escaped.len; i++) {
        char c = escaped.ptr[i];
        ASSERT((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == '~' || c == '%');
    }
    Str url;
    ASSERT(web_search_searxng_url(a, S("http://localhost:8888"), query, &url));
    Str want = str_fmt(a, "http://localhost:8888/search?q=%.*s&format=json", STR_ARG(escaped));
    ASSERT(str_eq(url, want));
    arena_free(a);
    return 0;
}
