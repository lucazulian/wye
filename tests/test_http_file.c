// Request files (.http, .rest): the format, variables and environments, the answer as the tab
// shows it, and a request sent to tests/fake_model as the editor sends it.
#include "test.h"

#include "base/json.h"
#include "net/http.h"
#include "net/http_file.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdlib.h>
#include <string.h>

TEST(http_file_parse_requests) {
    Arena *a = arena_new(0);
    Str text = S("@host = http://localhost:8080\n"
                 "# a comment above everything\n"
                 "\n"
                 "### Get a user\n"
                 "GET {{host}}/users/1 HTTP/1.1\n"
                 "    ?verbose=true\n"
                 "    &fields=name\n"
                 "Accept: application/json\n"
                 "// a comment among the headers\n"
                 "X-Empty:\n"
                 "\n"
                 "###\n"
                 "# @name create\n"
                 "POST {{host}}/users\n"
                 "Content-Type: application/json\n"
                 "\n"
                 "\n"
                 "{\"name\": \"ada\",\n"
                 " \"# not a comment\": 1}\n"
                 "\n"
                 "\n"
                 "### from a file\r\n"
                 "PUT http://x/y\r\n"
                 "\r\n"
                 "< ./body.json\r\n"
                 "###\n"
                 "http://only.a/url\n");
    HttpFile f = http_file_parse(a, text);
    CHECK_EQ(f.count, 4);
    CHECK_EQ(f.var_count, 1);
    CHECK_STR(f.vars[0].name, S("host"));
    CHECK_STR(f.vars[0].value, S("http://localhost:8080"));
    const HttpFileRequest *r = &f.requests[0];
    CHECK_STR(r->name, S("Get a user"));
    CHECK_STR(r->method, S("GET"));
    CHECK_STR(r->url, S("{{host}}/users/1?verbose=true&fields=name"));
    CHECK_EQ(r->header_count, 2);
    CHECK_STR(r->headers[0].name, S("Accept"));
    CHECK_STR(r->headers[0].value, S("application/json"));
    CHECK_STR(r->headers[1].name, S("X-Empty"));
    CHECK_STR(r->headers[1].value, S(""));
    CHECK_EQ(r->body.len, 0);
    CHECK(!r->error);
    CHECK_EQ(r->first_line, 3);
    CHECK_EQ(r->request_line, 4);
    CHECK_EQ(r->last_line, 10);
    r = &f.requests[1];
    CHECK_STR(r->name, S("create"));
    CHECK_STR(r->method, S("POST"));
    CHECK_STR(r->body, S("{\"name\": \"ada\",\n \"# not a comment\": 1}"));
    r = &f.requests[2];
    CHECK_STR(r->name, S("from a file"));
    CHECK_STR(r->method, S("PUT"));
    CHECK_STR(r->url, S("http://x/y"));
    CHECK_STR(r->body_file, S("./body.json"));
    CHECK_EQ(r->body.len, 0);
    r = &f.requests[3];
    CHECK_STR(r->method, S("GET"));
    CHECK_STR(r->url, S("http://only.a/url"));
    CHECK_EQ(r->name.len, 0);
    arena_free(a);
}

TEST(http_file_request_at_a_line) {
    Arena *a = arena_new(0);
    HttpFile f =
        http_file_parse(a, S("@a = 1\n\n###\nGET http://a/\n\n###\nGET http://b/\nX: y\n"));
    CHECK_EQ(f.count, 2);
    CHECK(http_file_request_at(&f, 0) == NULL); // only a variable
    CHECK(http_file_request_at(&f, 1) == NULL);
    CHECK(http_file_request_at(&f, 2) == &f.requests[0]);
    CHECK(http_file_request_at(&f, 4) == &f.requests[0]);
    CHECK(http_file_request_at(&f, 5) == &f.requests[1]);
    CHECK(http_file_request_at(&f, 7) == &f.requests[1]);
    CHECK(http_file_request_at(&f, 8) == &f.requests[1]); // the empty last line
    CHECK(http_file_request_at(&f, 9) == NULL);
    // A file without separators is one request.
    f = http_file_parse(a, S("\n\nDELETE http://a/1\n"));
    CHECK_EQ(f.count, 1);
    CHECK(http_file_request_at(&f, 0) == &f.requests[0]);
    CHECK_STR(f.requests[0].method, S("DELETE"));
    // Nothing at all.
    f = http_file_parse(a, S(""));
    CHECK_EQ(f.count, 0);
    f = http_file_parse(a, S("### only a name\n# and a comment\n"));
    CHECK_EQ(f.count, 0);
    arena_free(a);
}

TEST(http_file_says_what_is_wrong) {
    Arena *a = arena_new(0);
    HttpFile f = http_file_parse(a, S("GET http://a/\nno colon here\nOk: 1\n"));
    CHECK_EQ(f.count, 1);
    CHECK(f.requests[0].error && strstr(f.requests[0].error, "Name: value"));
    CHECK_EQ(f.requests[0].header_count, 1);
    f = http_file_parse(a, S("POST\n"));
    CHECK(f.requests[0].error && strstr(f.requests[0].error, "no URL"));
    f = http_file_parse(a, S("GET http://a/\n: value\n"));
    CHECK(f.requests[0].error != NULL);
    // A method is written in capitals: a lower-case word is a URL.
    f = http_file_parse(a, S("get http://a/\n"));
    CHECK_STR(f.requests[0].method, S("GET"));
    CHECK_STR(f.requests[0].url, S("get"));
    arena_free(a);
}

static const char *test_env(void *user, const char *name) {
    UNUSED(user);
    if (!strcmp(name, "TOKEN")) return "s3cret";
    if (!strcmp(name, "EMPTY")) return "";
    return NULL;
}

TEST(http_file_expands_variables) {
    Arena *a = arena_new(0);
    HttpFile f = http_file_parse(a, S("@host = http://h\n@base = {{host}}/api\n@loop = {{loop}}\n"
                                      "@host = http://later\nGET {{base}}/x\n"));
    HttpFileVar env[] = {{S("user"), S("ada")}, {S("host"), S("http://env")}};
    HttpVarSource src = {.env = env, .env_count = 2, .getenv = test_env};
    Str out, error;
    // A later definition wins, and the file's own variables win over the environment's.
    CHECK(http_file_expand(a, &f, &src, S("{{base}}/x?u={{ user }}"), &out, &error));
    CHECK_STR(out, S("http://later/api/x?u=ada"));
    CHECK(http_file_expand(a, &f, &src, S("Bearer {{$env TOKEN}}"), &out, &error));
    CHECK_STR(out, S("Bearer s3cret"));
    CHECK(http_file_expand(a, &f, &src, S("{{$env.TOKEN}}|{{$processEnv EMPTY}}|"), &out, &error));
    CHECK_STR(out, S("s3cret||"));
    CHECK(!http_file_expand(a, &f, &src, S("{{$env MISSING}}"), &out, &error));
    CHECK_STR(error, S("$env MISSING"));
    CHECK(!http_file_expand(a, &f, &src, S("a {{nobody}} b"), &out, &error));
    CHECK_STR(error, S("nobody"));
    CHECK(!http_file_expand(a, &f, &src, S("{{loop}}"), &out, &error));
    CHECK(str_find(error, S("loop")) != STR_NPOS);
    // Braces that do not close are text.
    CHECK(http_file_expand(a, &f, &src, S("{\"a\": {{\"b\": 1}"), &out, &error));
    CHECK_STR(out, S("{\"a\": {{\"b\": 1}"));
    // So are braces that name nothing, found by fuzz_http_file: they failed without a name.
    CHECK(http_file_expand(a, &f, &src, S("{{}}|{{  }}|{{user}}"), &out, &error));
    CHECK_STR(out, S("{{}}|{{  }}|ada"));
    // Built-in values.
    CHECK(http_file_expand(a, &f, &src, S("{{$uuid}}"), &out, &error));
    CHECK_EQ(out.len, 36);
    CHECK(out.ptr[14] == '4' && out.ptr[8] == '-');
    CHECK(http_file_expand(a, &f, &src, S("{{$timestamp}}"), &out, &error));
    CHECK(atoll(str_cstr(a, out)) > 1700000000);
    CHECK(http_file_expand(a, &f, &src, S("{{$randomInt}}"), &out, &error));
    CHECK(atoi(str_cstr(a, out)) < 1000);
    CHECK(!http_file_expand(a, &f, &src, S("{{$nothing}}"), &out, &error));
    // Without a file or a source, the process's environment.
    setenv("WYE_TEST_HTTP_VAR", "from the process", 1);
    CHECK(http_file_expand(a, NULL, NULL, S("{{$env WYE_TEST_HTTP_VAR}}"), &out, &error));
    CHECK_STR(out, S("from the process"));
    unsetenv("WYE_TEST_HTTP_VAR");
    arena_free(a);
}

TEST(http_file_environments) {
    Arena *a = arena_new(0);
    Str json = S("{ \"dev\": {\"host\": \"http://localhost\", \"port\": 8080, \"debug\": true,"
                 " \"ratio\": 1.5, \"skip\": null},\n"
                 "  \"prod\": {\"host\": \"https://example.org\"}, \"not_an_env\": 3 }");
    HttpFileVar vars[8];
    u32 n = 0;
    Str error;
    CHECK(http_file_env(a, json, S("dev"), vars, &n, 8, &error));
    CHECK_EQ(n, 4);
    CHECK_STR(vars[0].value, S("http://localhost"));
    CHECK_STR(vars[1].value, S("8080"));
    CHECK_STR(vars[2].value, S("true"));
    CHECK_STR(vars[3].value, S("1.5"));
    CHECK(!http_file_env(a, json, S("staging"), vars, &n, 8, &error));
    CHECK(str_find(error, S("staging")) != STR_NPOS);
    CHECK(!http_file_env(a, json, S("not_an_env"), vars, &n, 8, &error));
    CHECK(!http_file_env(a, S("[1, 2]"), S("dev"), vars, &n, 8, &error));
    CHECK(!http_file_env(a, S("{"), S("dev"), vars, &n, 8, &error));
    // The cap is kept.
    n = 7;
    CHECK(http_file_env(a, json, S("dev"), vars, &n, 8, &error));
    CHECK_EQ(n, 8);
    Str names[4];
    CHECK_EQ(http_file_env_names(a, json, names, 4), 2);
    CHECK_STR(names[0], S("dev"));
    CHECK_STR(names[1], S("prod"));
    CHECK_EQ(http_file_env_names(a, S("nonsense"), names, 4), 0);
    arena_free(a);
}

TEST(http_file_formats_the_answer) {
    Arena *a = arena_new(0);
    Str head = S("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nX-A: b\r\n\r\n");
    Str out = http_file_format_response(a, S("GET"), S("http://h/x"), 200, head,
                                        S("{\"a\":[1,2,{}],\"b\":\"x,y:{z}\",\"c\":[]}"), 12500000,
                                        false);
    CHECK_STR(out, S("HTTP/1.1 200 OK  (12 ms, 35 bytes)\n"
                     "GET http://h/x\n"
                     "Content-Type: application/json\n"
                     "X-A: b\n"
                     "\n"
                     "{\n"
                     "  \"a\": [\n"
                     "    1,\n"
                     "    2,\n"
                     "    {}\n"
                     "  ],\n"
                     "  \"b\": \"x,y:{z}\",\n"
                     "  \"c\": []\n"
                     "}\n"));
    // Text as it is; numbers kept exactly.
    out = http_file_format_response(a, S("POST"), S("http://h/"), 404,
                                    S("HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\n\r\n"),
                                    S("no such page"), 0, false);
    CHECK(str_ends_with(out, S("\n\nno such page\n")));
    CHECK(str_starts_with(out, S("HTTP/1.1 404 Not Found  (0 ms, 12 bytes)\nPOST http://h/\n")));
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""),
                                    S("[12345678901234567890, 1e400]"), 0, false);
    CHECK(str_ends_with(out, S("\n\n[12345678901234567890, 1e400]\n"))); // 1e400: shown as it is
    CHECK(str_starts_with(out, S("HTTP 200  (0 ms")));
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("[12345678901234567890, 2]"),
                                    0, false);
    CHECK(str_find(out, S("  12345678901234567890,\n")) != STR_NPOS);
    // Comments would be lost: such a body is shown as it came.
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("[1 // c\n,2]"), 0, false);
    CHECK(str_ends_with(out, S("\n\n[1 // c\n,2]\n")));
    // Binary, and a body that was cut.
    out =
        http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("\xff\xfe\x00\x01"), 0, false);
    CHECK(str_ends_with(out, S("(4 bytes of binary data)\n")));
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("{\"a\":"), 0, true);
    CHECK(str_find(out, S(", cut)")) != STR_NPOS);
    CHECK(str_ends_with(out, S("{\"a\":\n(the body was cut: it is larger than the limit)\n")));
    arena_free(a);
}

// --- against the scripted server ----------------------------------------------------------------

static int start_fake(Process **p) {
    char *argv[] = {WYE_FAKE_MODEL, NULL};
    *p = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(*p != NULL);
    ByteBuf out = {0};
    for (int i = 0; *p && i < 5000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len);
         i++) {
        channel_receive(process_channel(*p), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    int port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    array_free(&out);
    return port;
}

static void collect(void *user, Str bytes) {
    array_append((ByteBuf *)user, (const u8 *)bytes.ptr, bytes.len);
}

// The same steps as the editor's Send Request: parse, expand, send, format.
TEST(http_file_sends_a_request) {
    Process *p;
    int port = start_fake(&p);
    CHECK(port > 0);
    Arena *a = arena_new(0);
    char text[512];
    snprintf(text, sizeof text,
             "@base = http://127.0.0.1:%d\n"
             "### echo\n"
             "POST {{base}}/echo\n"
             "Authorization: Bearer {{$env TOKEN}}\n"
             "Content-Type: application/json\n"
             "\n"
             "{\"who\": \"{{user}}\"}\n",
             port);
    HttpFile f = http_file_parse(a, str_from_cstr(text));
    const HttpFileRequest *r = http_file_request_at(&f, 3);
    CHECK(r != NULL && !r->error);
    HttpFileVar env[] = {{S("user"), S("ada")}};
    HttpVarSource src = {.env = env, .env_count = 1, .getenv = test_env};
    Str url, body, error;
    HttpHeader headers[HTTP_FILE_MAX_HEADERS];
    CHECK(http_file_expand(a, &f, &src, r->url, &url, &error));
    CHECK(http_file_expand(a, &f, &src, r->body, &body, &error));
    for (u32 i = 0; i < r->header_count; i++) {
        headers[i].name = r->headers[i].name;
        CHECK(http_file_expand(a, &f, &src, r->headers[i].value, &headers[i].value, &error));
    }
    char method[16];
    snprintf(method, sizeof method, "%.*s", STR_ARG(r->method));
    HttpRequest req = {.method = method,
                       .url = url,
                       .headers = headers,
                       .header_count = r->header_count,
                       .body = body};
    HttpCall *c = http_start(&req, NULL, NULL);
    ByteBuf got = {0};
    u64 start = os_now_ns();
    while (http_poll(c, collect, &got) && os_now_ns() - start < 20000000000ull) os_sleep_ms(1);
    CHECK_EQ(http_status(c), 200);
    CHECK(http_error(c) == NULL);
    CHECK(str_starts_with(http_head(c), S("HTTP/1.1 200")));
    Str answer = {(const char *)got.items, got.len};
    JsonValue *v = json_parse(a, answer, NULL);
    CHECK(v != NULL);
    CHECK_STR(json_str(json_get(v, "method"), S("")), S("POST"));
    CHECK_STR(json_str(json_get(v, "body"), S("")), S("{\"who\": \"ada\"}"));
    CHECK(str_find(json_str(json_get(v, "head"), S("")), S("Authorization: Bearer s3cret")) !=
          STR_NPOS);
    Str shown = http_file_format_response(a, r->method, url, http_status(c), http_head(c), answer,
                                          os_now_ns() - start, false);
    CHECK(str_find(shown, S("\n  \"method\": \"POST\",\n")) != STR_NPOS);
    http_free(c);
    array_free(&got);
    arena_free(a);
    process_stop(p, 500);
}

// --- the edges of the format ---------------------------------------------------------------

TEST(http_file_edges_of_the_format) {
    Arena *a = arena_new(0);
    // Line ends of Windows, a header right after the request line.
    HttpFile f = http_file_parse(a, S("GET http://a/b\r\nX-One: y\r\n\r\nbody\r\n"));
    CHECK_STR(f.requests[0].url, S("http://a/b"));
    CHECK_STR(f.requests[0].headers[0].value, S("y"));
    CHECK_STR(f.requests[0].body, S("body"));
    // Names of variables: letters, digits and _ - . only, the first character too.
    f = http_file_parse(a, S("@good.v-1_x = 2\n@a b = 3\nGET http://h/\n"));
    CHECK_EQ(f.var_count, 1);
    CHECK_STR(f.vars[0].name, S("good.v-1_x"));
    CHECK_STR(f.requests[0].url, S("@a")); // "@a b = 3" is no variable: it is the request line
    f = http_file_parse(a, S("@$x = 1\n"));
    CHECK_EQ(f.var_count, 0);
    CHECK_EQ(f.count, 1);
    f = http_file_parse(a, S("@ = 1\n@x 1\n"));
    CHECK_EQ(f.var_count, 0);
    // At most HTTP_FILE_MAX_VARS variables are kept.
    Str many = S("");
    for (u32 i = 0; i < HTTP_FILE_MAX_VARS + 10; i++)
        many = str_fmt(a, "%.*s@v%u = %u\n", STR_ARG(many), i, i);
    f = http_file_parse(a, str_fmt(a, "%.*sGET http://h/\n", STR_ARG(many)));
    CHECK_EQ(f.var_count, HTTP_FILE_MAX_VARS);
    CHECK_STR(f.vars[HTTP_FILE_MAX_VARS - 1].value, str_fmt(a, "%u", HTTP_FILE_MAX_VARS - 1));
    // A header's name is printable ASCII, its first character too.
    f = http_file_parse(a, S("GET http://h/\n\xc3\xa9X: y\n"));
    CHECK(f.requests[0].error != NULL);
    CHECK_EQ(f.requests[0].header_count, 0);
    // `<` alone, or followed by nothing, is a body like any other.
    f = http_file_parse(a, S("POST http://h/\n\n< \n"));
    CHECK_STR(f.requests[0].body, S("< "));
    CHECK_EQ(f.requests[0].body_file.len, 0);
    f = http_file_parse(a, S("POST http://h/\n\n<x\n"));
    CHECK_STR(f.requests[0].body, S("<x"));
    arena_free(a);
}

TEST(http_file_variables_in_depth_and_builtins) {
    Arena *a = arena_new(0);
    HttpFile f = http_file_parse(a, S("@a = <{{b}}>\n@b = [{{c}}]\n@c = x\nGET http://h/\n"));
    Str out, error;
    CHECK(http_file_expand(a, &f, NULL, S("{{a}}"), &out, &error));
    CHECK_STR(out, S("<[x]>"));
    // A UUID of version 4 and of the RFC's variant.
    for (int i = 0; i < 20; i++) {
        CHECK(http_file_expand(a, &f, NULL, S("{{$uuid}}"), &out, &error));
        CHECK_EQ(out.len, 36);
        for (usize k = 0; k < out.len; k++) {
            bool dash = k == 8 || k == 13 || k == 18 || k == 23;
            CHECK(dash ? out.ptr[k] == '-' : strchr("0123456789abcdef", out.ptr[k]) != NULL);
        }
        CHECK(out.ptr[14] == '4');
        CHECK(strchr("89ab", out.ptr[19]) != NULL);
        CHECK(http_file_expand(a, &f, NULL, S("{{$randomInt}}"), &out, &error));
        CHECK(out.len >= 1 && out.len <= 3);
        CHECK(strtoul(str_cstr(a, out), NULL, 10) <= 999);
    }
    arena_free(a);
}

TEST(http_file_formats_json_with_care) {
    Arena *a = arena_new(0);
    // A `/` inside a string is no comment, even after an escaped quote.
    Str out = http_file_format_response(a, S("GET"), S("u"), 200, S(""),
                                        S("{\"u\":\"a\\\"b/c\",\"e\":{ },\"f\":[ \n ]}"), 0, false);
    CHECK(str_ends_with(out, S("\n\n{\n  \"u\": \"a\\\"b/c\",\n  \"e\": {},\n  \"f\": []\n}\n")));
    // A body that ends its last line keeps one line end.
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("line\n"), 0, false);
    CHECK(str_ends_with(out, S("\n\nline\n")));
    CHECK(!str_ends_with(out, S("line\n\n")));
    // A scalar is shown as it is.
    out = http_file_format_response(a, S("GET"), S("u"), 200,
                                    S("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"),
                                    S("42"), 0, false);
    CHECK(str_ends_with(out, S("\n\n42\n")));
    arena_free(a);
}

TEST(http_file_more_edges) {
    Arena *a = arena_new(0);
    // A name right after the comment marks, and a request line that is indented.
    HttpFile f = http_file_parse(a, S("//@name tight\n#@name tighter\n   GET http://h/\n"));
    CHECK_STR(f.requests[0].name, S("tighter"));
    CHECK_STR(f.requests[0].method, S("GET"));
    CHECK_STR(f.requests[0].url, S("http://h/"));
    f = http_file_parse(a, S("//@name only\nGET http://h/\n"));
    CHECK_STR(f.requests[0].name, S("only"));
    // "@ = 1" names no variable: it is the request line.
    f = http_file_parse(a, S("@ = 1\n"));
    CHECK_EQ(f.var_count, 0);
    CHECK_STR(f.requests[0].url, S("@"));
    // A space or DEL inside a header's name.
    f = http_file_parse(a, S("GET http://h/\nX Y: v\n"));
    CHECK(f.requests[0].error != NULL);
    f = http_file_parse(a, S("GET http://h/\nX\x7fY: v\n"));
    CHECK(f.requests[0].error != NULL);
    f = http_file_parse(a, S("GET http://h/\nX~Y: v\n"));
    CHECK(f.requests[0].error == NULL);
    arena_free(a);
}

// Variables may use variables eight deep; the ninth is taken for a loop.
TEST(http_file_variables_eight_deep) {
    Arena *a = arena_new(0);
    Str eight = S(""), nine = S("");
    for (u32 i = 0; i < 8; i++)
        eight = str_fmt(a, "%.*s@v%u = {{v%u}}\n", STR_ARG(eight), i, i + 1);
    for (u32 i = 0; i < 9; i++) nine = str_fmt(a, "%.*s@v%u = {{v%u}}\n", STR_ARG(nine), i, i + 1);
    HttpFile f = http_file_parse(a, str_fmt(a, "%.*s@v8 = end\nGET http://h/\n", STR_ARG(eight)));
    Str out, error;
    CHECK(http_file_expand(a, &f, NULL, S("{{v0}}"), &out, &error));
    CHECK_STR(out, S("end"));
    f = http_file_parse(a, str_fmt(a, "%.*s@v9 = end\nGET http://h/\n", STR_ARG(nine)));
    CHECK(!http_file_expand(a, &f, NULL, S("{{v0}}"), &out, &error));
    CHECK(str_find(error, S("loop")) != STR_NPOS);
    // Without a source of variables, a name nobody defines is missing.
    CHECK(!http_file_expand(a, &f, NULL, S("{{nope}}"), &out, &error));
    CHECK_STR(error, S("nope"));
    arena_free(a);
}

TEST(http_file_answer_time_in_milliseconds) {
    Arena *a = arena_new(0);
    Str out =
        http_file_format_response(a, S("GET"), S("u"), 204, S(""), S(""), 2000000000ull, false);
    CHECK(str_starts_with(out, S("HTTP 204  (2000 ms, 0 bytes)\n")));
    arena_free(a);
}

TEST(http_file_last_edges) {
    Arena *a = arena_new(0);
    // Names: `=` after @name, nothing glued to it, a name glued to ###.
    HttpFile f = http_file_parse(a, S("# @name=eq\nGET http://h/\n###tight\nGET http://i/\n"
                                      "### x\n# @named y\nGET http://j/\n"));
    CHECK_STR(f.requests[0].name, S("eq"));
    CHECK_STR(f.requests[1].name, S("tight"));
    CHECK_STR(f.requests[2].name, S("x"));
    f = http_file_parse(a, S("#    @name    spaced   \nGET http://h/\n"));
    CHECK_STR(f.requests[0].name, S("spaced"));
    // A file that starts with a blank line.
    f = http_file_parse(a, S("\nGET http://h/\n"));
    CHECK_EQ(f.requests[0].request_line, 1);
    // "@x 1" has no `=`: it is the request line.
    f = http_file_parse(a, S("@x 1\n"));
    CHECK_EQ(f.count, 1);
    CHECK_EQ(f.var_count, 0);
    // Header names: a control character first, `!` allowed; 64 headers at most.
    f = http_file_parse(a, S("GET http://h/\n\x01X: y\n"));
    CHECK(f.requests[0].error != NULL);
    f = http_file_parse(a, S("GET http://h/\nX!: y\n"));
    CHECK(f.requests[0].error == NULL);
    Str many = S("GET http://h/\n");
    for (u32 i = 0; i < HTTP_FILE_MAX_HEADERS + 2; i++)
        many = str_fmt(a, "%.*sH%u: v\n", STR_ARG(many), i);
    f = http_file_parse(a, str_fmt(a, "%.*s\nbody\n", STR_ARG(many)));
    CHECK_EQ(f.requests[0].header_count, HTTP_FILE_MAX_HEADERS);
    CHECK(f.requests[0].error && strstr(f.requests[0].error, "too many"));
    CHECK_STR(f.requests[0].body, S("body"));
    arena_free(a);
}

TEST(http_file_last_variables) {
    Arena *a = arena_new(0);
    Str out, error;
    // Random values differ from one use to the next, and use every hex digit.
    Str seen = S(""), one;
    bool odd = false, differ = false;
    for (int i = 0; i < 20; i++) {
        CHECK(http_file_expand(a, NULL, NULL, S("{{$uuid}}"), &one, &error));
        for (usize k = 0; k < one.len; k++) {
            CHECK(one.ptr[k] && memchr("0123456789abcdef-", one.ptr[k], 17));
            odd |= one.ptr[k] != '-' && strchr("13579bdf", one.ptr[k]) != NULL;
        }
        differ |= seen.len && !str_eq(seen, one);
        seen = one;
    }
    CHECK(odd && differ);
    differ = false;
    for (int i = 0; i < 30; i++) {
        CHECK(http_file_expand(a, NULL, NULL, S("{{$randomInt}}"), &one, &error));
        differ |= i && !str_eq(seen, one);
        seen = one;
    }
    CHECK(differ);
    // An environment's variables without a file.
    HttpFileVar env[] = {{S("user"), S("ada")}};
    HttpVarSource src = {.env = env, .env_count = 1};
    CHECK(http_file_expand(a, NULL, &src, S("{{user}}"), &out, &error));
    CHECK_STR(out, S("ada"));
    // The first failure is the one named.
    HttpFile f = http_file_parse(a, S("@loop = {{loop}}\n@a = {{missing}}\nGET http://h/\n"));
    CHECK(!http_file_expand(a, &f, NULL, S("{{loop}}{{nobody}}"), &out, &error));
    CHECK(str_find(error, S("loop")) != STR_NPOS);
    CHECK(!http_file_expand(a, &f, NULL, S("{{a}}{{nobody}}"), &out, &error));
    CHECK_STR(error, S("missing"));
    // The second environment of a file.
    HttpFileVar vars[4];
    u32 n = 0;
    CHECK(http_file_env(a, S("{\"dev\": {\"x\": \"1\"}, \"prod\": {\"x\": \"2\"}}"), S("prod"),
                        vars, &n, 4, &error));
    CHECK_EQ(n, 1);
    CHECK_STR(vars[0].value, S("2"));
    arena_free(a);
}

TEST(http_file_last_formatting) {
    Arena *a = arena_new(0);
    // Spaces between the tokens go; a comment after the value keeps the body as it came.
    Str out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("{\"a\" : 1 , \"b\":2}"),
                                        0, false);
    CHECK(str_ends_with(out, S("\n\n{\n  \"a\": 1,\n  \"b\": 2\n}\n")));
    out = http_file_format_response(a, S("GET"), S("u"), 200, S(""), S("{\"a\":\"x\"} // c"), 0,
                                    false);
    CHECK(str_ends_with(out, S("\n\n{\"a\":\"x\"} // c\n")));
    // No headers: one blank line. Milliseconds are whole.
    out = http_file_format_response(a, S("GET"), S("u"), 204, S("HTTP/1.1 204 No Content\r\n\r\n"),
                                    S(""), 999999999ull, false);
    CHECK_STR(out, S("HTTP/1.1 204 No Content  (999 ms, 0 bytes)\nGET u\n\n"));
    arena_free(a);
}

TEST(http_file_final_edges) {
    Arena *a = arena_new(0);
    HttpFile f = http_file_parse(a, S("# @name =spaced\nGET http://h/\n"));
    CHECK_STR(f.requests[0].name, S("spaced"));
    // The first name nobody defines is the one named.
    Str out, error;
    CHECK(!http_file_expand(a, &f, NULL, S("{{nobody}}{{other}}"), &out, &error));
    CHECK_STR(error, S("nobody"));
    // Both halves of every byte of a UUID take every value: odd low halves appear too.
    bool odd_low = false;
    for (int i = 0; i < 20; i++) {
        CHECK(http_file_expand(a, NULL, NULL, S("{{$uuid}}"), &out, &error));
        u32 digit = 0;
        for (usize k = 0; k < out.len; k++) {
            if (out.ptr[k] == '-') continue;
            if (digit++ % 2 == 1) odd_low |= strchr("13579bdf", out.ptr[k]) != NULL;
        }
    }
    CHECK(odd_low);
    arena_free(a);
}
