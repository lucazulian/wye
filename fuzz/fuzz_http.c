// Everything a model's service, an MCP server or an external agent can send.
//  - a response parsed whole and parsed in pieces gives the same status and
//    the same body, never more than the limit, on arbitrary bytes and on
//    responses assembled from the parts of the grammar;
//  - bytes sent in chunks come back as they were;
//  - server-sent events are the same however the stream is cut;
//  - any event goes through the three providers' parsers, and whatever answer they
//    built can be sent back as well-formed JSON;
//  - lines, tool lists and tool results of MCP never crash;
//  - what an external agent's blocks and tool calls show as is valid UTF-8.
#include "ai/acp.h"
#include "net/http.h"
#include "ai/mcp.h"
#include "ai/provider.h"
#include "base/arena.h"
#include "base/json.h"
#include "base/utf8.h"

#include <stdio.h>

static void collect(void *user, Str bytes) {
    array_append((ByteBuf *)user, (const u8 *)bytes.ptr, bytes.len);
}

static Str buf_str(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

#define BODY_LIMIT 600

// Returns the status, or -1; the body so far either way.
static int parse_in(Str s, const u8 *cuts, usize cut_count, ByteBuf *body) {
    HttpParser p;
    http_parser_init(&p, BODY_LIMIT, collect, body);
    bool ok = true;
    usize at = 0;
    for (usize i = 0; at < s.len && ok; i++) {
        usize piece = cut_count ? 1 + cuts[i % cut_count] % 17 : s.len;
        ok = http_parser_feed(&p, str_sub(s, at, at + piece));
        at += piece;
    }
    bool whole = ok && http_parser_finish(&p);
    ASSERT(p.body_bytes <= BODY_LIMIT && body->len == p.body_bytes);
    ASSERT(p.head.len <= HTTP_MAX_HEAD + 1);
    ASSERT(whole || p.error != NULL);
    Str v;
    if (p.status) {
        ASSERT(p.status >= 100 && p.status <= 999);
        http_parser_header(&p, "content-type", &v);
    }
    int status = whole ? p.status : -1;
    http_parser_free(&p);
    return status;
}

static void check_response(Str s, const u8 *data, usize size) {
    ByteBuf whole = {0}, pieces = {0}, bytes = {0};
    int a = parse_in(s, NULL, 0, &whole);
    int b = parse_in(s, data, size, &pieces);
    int c = parse_in(s, (const u8 *)"", 1, &bytes); // a byte at a time
    ASSERT(a == b && a == c);
    // What was delivered before a failure may differ in length only by where
    // the failure was noticed; a response that is accepted is the same.
    if (a >= 0) ASSERT(str_eq(buf_str(&whole), buf_str(&pieces)));
    if (a >= 0) ASSERT(str_eq(buf_str(&whole), buf_str(&bytes)));
    array_free(&whole);
    array_free(&pieces);
    array_free(&bytes);
}

// The input as a chunked body, cut where its own bytes say.
static void check_chunked(const u8 *data, usize size) {
    ByteBuf out = {0}, body = {0};
    const char *head = "HTTP/1.1 200 OK\r\ntransfer-encoding: Chunked\r\n\r\n";
    array_append(&out, (const u8 *)head, strlen(head));
    usize len = MIN(size, BODY_LIMIT);
    for (usize at = 0; at < len;) {
        usize n = MIN(len - at, 1 + (usize)data[at] % 40);
        char line[48];
        int k = snprintf(line, sizeof line, data[at] & 1 ? "%zx\r\n" : "%zX;x=\"y\"\r\n", n);
        array_append(&out, (const u8 *)line, (usize)k);
        array_append(&out, data + at, n);
        array_append(&out, (const u8 *)"\r\n", 2);
        at += n;
    }
    array_append(&out, (const u8 *)"0\r\nX-T: 1\r\n\r\n", 13);
    ASSERT(parse_in(buf_str(&out), data, size, &body) == 200);
    ASSERT(body.len == len && (len == 0 || memcmp(body.items, data, len) == 0));
    array_free(&out);
    array_free(&body);
}

typedef struct Events {
    ByteBuf log;
    u32 count;
} Events;

static void on_event(void *user, Str event, Str data) {
    Events *e = user;
    ASSERT(event.len < 64);
    ASSERT(!memchr(event.ptr ? event.ptr : "", '\n', event.len));
    array_append(&e->log, (const u8 *)event.ptr, event.len);
    array_push(&e->log, 0);
    array_append(&e->log, (const u8 *)data.ptr, data.len);
    array_push(&e->log, 0);
    e->count++;
}

static void check_sse(Str s, const u8 *cuts, usize cut_count) {
    Events whole = {0}, pieces = {0};
    SseParser p;
    sse_init(&p, 300);
    bool a = sse_feed(&p, s, on_event, &whole);
    sse_free(&p);
    sse_init(&p, 300);
    bool b = true;
    usize at = 0;
    for (usize i = 0; at < s.len && b; i++) {
        usize piece = cut_count ? 1 + cuts[i % cut_count] % 9 : 1;
        b = sse_feed(&p, str_sub(s, at, at + piece), on_event, &pieces);
        at += piece;
    }
    ASSERT(p.line.len <= 300 + 1 && p.data.len <= 300 + 1);
    sse_free(&p);
    ASSERT(a == b);
    if (a) ASSERT(whole.count == pieces.count && str_eq(buf_str(&whole.log), buf_str(&pieces.log)));
    array_free(&whole.log);
    array_free(&pieces.log);
}

static void on_text(void *user, Str delta) {
    *(usize *)user += delta.len;
}

static void on_tool(void *user, Str name) {
    *(usize *)user += name.len;
}

// The answer a stream left behind goes into the next request: it has to be
// JSON whatever the events were.
static void check_answer(Arena *a, ModelStream *s, AiProvider provider) {
    AiConfig config = {0};
    ai_config_default(&config);
    config.provider = provider;
    AiConversation conv = {0};
    AiMessage *m = ai_add_message(&conv, false);
    ai_add_block(m, AI_TEXT, S("hi"), S(""), S(""), false);
    m = ai_add_message(&conv, true);
    for (usize i = 0; i < s->message.blocks.len; i++) {
        const AiBlock *b = &s->message.blocks.items[i];
        ASSERT(b->text && b->id && b->name);
        ai_add_block(m, b->kind, str_from_cstr(b->text), str_from_cstr(b->id),
                     str_from_cstr(b->name), b->is_error);
        if (b->signature)
            ai_block_set_signature(&array_last(&m->blocks), str_from_cstr(b->signature));
    }
    m = ai_add_message(&conv, false);
    for (usize i = 0; i < s->message.blocks.len; i++) {
        const AiBlock *b = &s->message.blocks.items[i];
        if (b->kind == AI_TOOL_USE)
            ai_add_block(m, AI_TOOL_RESULT, S("r"), str_from_cstr(b->id), S(""), false);
    }
    ai_add_block(m, AI_TEXT, S("go on"), S(""), S(""), false);
    AiRequest r = {.config = &config,
                   .model = config.model,
                   .system = S("s"),
                   .conversation = &conv,
                   .max_tokens = 100};
    ByteBuf out = {0};
    ai_build_body(&r, &out);
    ASSERT(json_parse(a, buf_str(&out), NULL) != NULL);
    array_free(&out);
    ai_conversation_free(&conv);
    ai_config_free(&config);
}

static void check_stream(Arena *a, const Str *events, usize count) {
    static const AiProvider k_providers[] = {AI_ANTHROPIC, AI_OPENAI, AI_GEMINI};
    for (usize provider = 0; provider < ARRAY_LEN(k_providers); provider++) {
        ModelStream s;
        usize seen = 0;
        model_stream_init(&s, k_providers[provider]);
        s.on_text = on_text;
        s.on_tool = on_tool;
        s.user = &seen;
        for (usize i = 0; i < count; i++) {
            bool was_done = s.done;
            usize blocks = s.message.blocks.len;
            model_stream_event(&s, S(""), events[i]);
            // Nothing is added to an answer that is over.
            if (was_done) ASSERT(s.done && s.message.blocks.len == blocks);
        }
        model_stream_end(&s);
        ASSERT(memchr(s.error, 0, sizeof s.error) &&
               memchr(s.stop_reason, 0, sizeof s.stop_reason));
        ASSERT(s.message.blocks.len <= 4096);
        check_answer(a, &s, s.provider);
        model_stream_free(&s);
    }
}

static void check_mcp(Arena *a, Str s) {
    ByteBuf in = {0};
    array_append(&in, (const u8 *)s.ptr, s.len);
    usize pos = 0;
    Str line;
    int r;
    for (usize last = 0; (r = jsonl_next(&in, &pos, 64, &line)) > 0; last = pos) {
        ASSERT(pos > last && line.len <= 64);
        ASSERT(!memchr(line.ptr ? line.ptr : "", '\n', line.len));
    }
    ASSERT(pos <= in.len);
    array_free(&in);
    const JsonValue *v = json_parse(a, s, NULL);
    if (!v) return;
    McpTool tools[8];
    u32 n = mcp_parse_tools(v, tools, 8);
    ASSERT(n <= 8);
    for (u32 i = 0; i < n; i++) {
        ASSERT(tools[i].name[0] && tools[i].description);
        const JsonValue *schema = json_parse(a, str_from_cstr(tools[i].schema), NULL);
        ASSERT(schema && schema->type == JSON_OBJECT);
        mcp_tool_free(&tools[i]);
    }
    bool is_error;
    Str text = mcp_parse_result(v, a, &is_error);
    ASSERT(text.len == 0 || text.ptr != NULL);
    // No folder for pictures: nothing is written.
    ASSERT(utf8_valid(acp_block_markdown(a, v, NULL)));
    ASSERT(utf8_valid(acp_tool_markdown(a, v, NULL)));
    // Where a tool call says the agent is: a path that is text of the input, or nothing.
    Str where = {0};
    u32 where_line = 0;
    if (acp_tool_location(v, &where, &where_line)) ASSERT(where.len > 0 && where.ptr != NULL);
    // The file its diffs change: likewise.
    Str changed = {0};
    if (acp_tool_diff_path(v, &changed)) ASSERT(changed.len > 0 && changed.ptr != NULL);
    // A sign-in's command line: nothing a terminal would act on but the words themselves.
    Str login = acp_login_line(a, v);
    ASSERT(!login.len || (login.ptr[0] == '\'' && login.ptr[login.len - 1] == '\''));
    for (usize i = 0; i < login.len; i++) ASSERT((u8)login.ptr[i] >= 0x20 && login.ptr[i] != 0x7f);
    for (u32 i = 0; v->type == JSON_ARRAY && i < v->item_count; i++)
        ASSERT(utf8_valid(acp_block_markdown(a, v->items[i], NULL)));
}

static void check_url(Str s) {
    HttpUrl u;
    if (!http_parse_url(s, &u)) return;
    ASSERT(u.port != 0 && u.host[0] && u.path[0] == '/');
    for (const char *c = u.host; *c; c++) ASSERT((u8)*c > ' ' && *c != '/' && *c != '@');
    for (const char *c = u.path; *c; c++) ASSERT((u8)*c > ' ' && (u8)*c != 0x7f);
    // And what would be sent for it holds exactly the lines it should.
    ByteBuf out = {0};
    HttpHeader h = {S("X-A"), S("b")};
    HttpRequest req = {.method = "GET", .url = s, .headers = &h, .header_count = 1};
    if (http_build_request(&req, &u, &out)) {
        usize lines = 0, plain = 0;
        for (usize i = 0; i < out.len; i++) lines += out.items[i] == '\n';
        HttpUrl simple;
        ByteBuf other = {0};
        req.url = S("http://h/");
        ASSERT(http_parse_url(req.url, &simple) && http_build_request(&req, &simple, &other));
        for (usize i = 0; i < other.len; i++) plain += other.items[i] == '\n';
        ASSERT(lines == plain);
        array_free(&other);
        req.url = s;
    }
    array_clear(&out);
    if (http_build_curl_config(&req, &out)) {
        usize lines = 0;
        for (usize i = 0; i < out.len; i++) lines += out.items[i] == '\n';
        ASSERT(lines >= 3);
        for (usize i = 0; i < out.len; i++) ASSERT(out.items[i] != '\r');
    }
    array_free(&out);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    // A copy, so reads past the end are caught.
    Str s = str_dup(a, (Str){(const char *)data, size});
    check_response(s, data, size);
    check_chunked(data, size);
    check_sse(s, data, size);
    check_stream(a, &s, 1);
    check_mcp(a, s);
    check_url(s);

    // Random bytes rarely make a response: assemble some from the grammar.
    static const char *const http[] = {
        "HTTP/1.1 200 OK\r\n",
        "HTTP/1.0 404 Not Found\r\n",
        "HTTP/1.1 100 Continue\r\n\r\n",
        "HTTP/1.1 204 No Content\r\n",
        "HTTP/1.1 ",
        "200",
        "Content-Length: ",
        "content-length:",
        "Transfer-Encoding: chunked\r\n",
        "Transfer-Encoding: gzip, chunked\r\n",
        "Connection: close\r\n",
        "X-Thing: value\r\n",
        "\r\n",
        "\n",
        "\r",
        "0",
        "5",
        "a",
        "1f",
        "ffffffffffffffff",
        ";ext=1",
        "hello",
        "0123456789",
        " ",
        ":",
        "-",
        "0\r\n\r\n",
        "5\r\nhello\r\n",
        "Trailer: x\r\n",
        "18446744073709551616",
    };
    static const char *const sse[] = {
        "data: ",
        "data:",
        "event: ",
        "event:",
        "id: 1\n",
        ": note\n",
        "\n",
        "\r",
        "\r\n",
        "\n\n",
        "x",
        "message",
        "{}",
        " ",
        "retry: 5\n",
        "data\n",
        "long-long-long-name",
    };
    static const char *const events[] = {
        "{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":3}}}",
        "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\","
        "\"text\":\"\"}}",
        "{\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\","
        "\"id\":\"t1\",\"name\":\"read_file\",\"input\":{}}}",
        "{\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"thinking\","
        "\"thinking\":\"\",\"signature\":\"\"}}",
        "{\"type\":\"content_block_start\",\"index\":3,\"content_block\":{\"type\":\"fallback\"}}",
        "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"new\",\"x\":["
        "1]}}",
        "{\"type\":\"content_block_start\",\"index\":70000,\"content_block\":{\"type\":\"text\"}}",
        "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":"
        "\"a\"}}",
        "{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\","
        "\"partial_json\":\"{\\\"p\\\":\"}}",
        "{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\","
        "\"partial_json\":\"1}\"}}",
        "{\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"thinking_delta\","
        "\"thinking\":\"h\"}}",
        "{\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"signature_delta\","
        "\"signature\":\"s\"}}",
        "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\","
        "\"partial_json\":\"x\"}}",
        "{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":"
        "7}}",
        "{\"type\":\"content_block_stop\",\"index\":0}",
        "{\"type\":\"content_block_stop\",\"index\":1}",
        "{\"type\":\"content_block_stop\",\"index\":2}",
        "{\"type\":\"content_block_stop\",\"index\":3}",
        "{\"type\":\"content_block_stop\"}",
        "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":"
        "{\"output_tokens\":4}}",
        "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":7}}",
        "{\"type\":\"message_stop\"}",
        "{\"type\":\"ping\"}",
        "{\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"x\"}}",
        "{\"type\":\"error\",\"error\":7}",
        "{\"choices\":[{\"delta\":{\"content\":\"a\"}}]}",
        "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c\",\"function\":"
        "{\"name\":\"f\",\"arguments\":\"{\"}}]}}]}",
        "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"}\"}}"
        "]}}]}",
        "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":3,\"function\":{\"name\":\"g\"}}]}}]"
        "}",
        "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":-2}, 7, {\"index\":99999}]}}]}",
        "{\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}",
        "{\"choices\":[{\"delta\":{},\"finish_reason\":\"length\"}],\"usage\":{\"prompt_tokens\":1}"
        "}",
        "{\"choices\":7}",
        "{\"error\":{\"message\":\"no\"}}",
        "[DONE]",
        "{\"tools\":[{\"name\":\"a\",\"description\":\"d\",\"inputSchema\":{\"type\":\"object\"}},"
        "{\"name\":\"b\",\"inputSchema\":[]},{\"name\":7},7],\"nextCursor\":\"c\"}",
        "{\"content\":[{\"type\":\"text\",\"text\":\"a\"},{\"type\":\"image\"},7,{\"type\":"
        "\"text\"}],"
        "\"isError\":true}",
        "{\"content\":7,\"isError\":\"yes\"}",
    };
    ByteBuf response = {0}, stream = {0};
    Str list[48];
    usize count = 0;
    for (usize i = 0; i < size && i < 48; i++) {
        const char *part = http[data[i] % ARRAY_LEN(http)];
        array_append(&response, (const u8 *)part, strlen(part));
        part = sse[data[i] % ARRAY_LEN(sse)];
        array_append(&stream, (const u8 *)part, strlen(part));
        Str event = str_from_cstr(events[data[i] % ARRAY_LEN(events)]);
        // Now and then an event cut short or with a byte changed.
        if (data[i] >= 200 && event.len > 4) {
            char *copy = (char *)str_dup(a, event).ptr;
            if (data[i] & 1)
                event = (Str){copy, event.len - 1 - data[i] % 3};
            else
                copy[(usize)data[i] * 7 % event.len] = (char)data[(i + 1) % size],
                                          event = (Str){copy, event.len};
        }
        list[count++] = event;
        check_mcp(a, event);
    }
    check_response(buf_str(&response), data, size);
    check_sse(buf_str(&stream), data, size);
    check_stream(a, list, count);
    array_free(&response);
    array_free(&stream);
    arena_free(a);
    return 0;
}
