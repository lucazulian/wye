// What reaches Wye from an MCP server at an address and from the pages of MCP Apps, from
// arbitrary bytes:
//  - a request to the loopback server (net/http_serve) is taken whole, wanted longer or refused,
//    and a request taken lies within the bytes; a form's values decode or are refused;
//  - an answer of the Streamable HTTP transport (ai/mcp_http) hands on the same messages
//    however it is cut, as a stream of events and as a JSON body;
//  - a tool list, a tool result, an app's page (resources/read) and the security policy made
//    from its _meta never crash, and the policy holds no character that could end a directive;
//  - a picture service's answer (ai/image_gen) gives a picture of a known type, or a reason.
#include "ai/image_gen.h"
#include "ai/mcp.h"
#include "ai/mcp_apps.h"
#include "ai/mcp_http.h"
#include "net/http_serve.h"

#include <string.h>

static void take(void *user, Str message) {
    ByteBuf *b = user;
    array_append(b, (const u8 *)message.ptr, message.len);
    array_push(b, '\n');
}

static void read_in(Str type, Str in, const u8 *cuts, usize cut_count, ByteBuf *out) {
    McpHttpReader r;
    mcp_http_reader_init(&r, type);
    usize at = 0;
    for (usize i = 0; at < in.len; i++) {
        usize piece = cut_count ? 1 + cuts[i % cut_count] % 23 : in.len;
        mcp_http_reader_feed(&r, str_sub(in, at, at + piece), take, out);
        at += piece;
    }
    mcp_http_reader_end(&r, take, out);
    ASSERT(memchr(r.last_id, 0, sizeof r.last_id));
    mcp_http_reader_free(&r);
}

static bool within(Str part, Str whole) {
    return !part.len || (part.ptr >= whole.ptr && part.ptr + part.len <= whole.ptr + whole.len);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str in = {(const char *)data, size};
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;

    HttpServeRequest req;
    usize used = 0;
    int got = http_serve_parse(in, &req, &used);
    ASSERT(got >= -1 && got <= 1);
    if (got == 1) {
        ASSERT(used <= size);
        Str taken = str_sub(in, 0, used);
        ASSERT(within(req.method, taken) && within(req.target, taken) && within(req.body, taken));
        ASSERT(req.body.len <= HTTP_SERVE_BODY_MAX);
        Str v;
        http_serve_header(&req, "host", &v);
        http_form_value(req.query, "code", a, &v);
    }
    Str v;
    if (http_form_value(in, "a", a, &v)) {
        // What is encoded reads back the same.
        Str again;
        Str form = str_fmt(a, "a=%.*s", STR_ARG(http_form_encode(a, v)));
        ASSERT(http_form_value(form, "a", a, &again) && str_eq(again, v));
    }

    // The same messages however the answer is cut.
    ByteBuf whole = {0}, pieces = {0};
    read_in(S("text/event-stream"), in, NULL, 0, &whole);
    read_in(S("text/event-stream"), in, data, size, &pieces);
    ASSERT(whole.len == pieces.len &&
           (!whole.len || !memcmp(whole.items, pieces.items, whole.len)));
    array_clear(&whole);
    array_clear(&pieces);
    read_in(S("application/json"), in, NULL, 0, &whole);
    read_in(S("application/json"), in, data, size, &pieces);
    ASSERT(whole.len == pieces.len &&
           (!whole.len || !memcmp(whole.items, pieces.items, whole.len)));
    array_free(&whole);
    array_free(&pieces);

    const JsonValue *j = json_parse(a, in, NULL);
    McpTool tools[16];
    u32 n = mcp_parse_tools(j, tools, 16);
    ASSERT(n <= 16);
    for (u32 i = 0; i < n; i++) {
        ASSERT(tools[i].name && tools[i].name[0]);
        ASSERT(tools[i].visibility & (MCP_VISIBLE_MODEL | MCP_VISIBLE_APP));
        if (tools[i].ui_resource) ASSERT(!strncmp(tools[i].ui_resource, "ui://", 5));
        mcp_tool_free(&tools[i]);
    }
    bool is_error;
    mcp_parse_result(j, a, &is_error);
    Str html, meta;
    if (mcp_parse_ui_resource(j, S("ui://x/y"), a, &html, &meta)) {
        Str csp = mcp_apps_csp(a, meta);
        for (usize i = 0; i < csp.len; i++) ASSERT(csp.ptr[i] != ',' && csp.ptr[i] != '\n');
    }
    Str csp = mcp_apps_csp(a, in);
    for (usize i = 0; i < csp.len; i++)
        ASSERT(csp.ptr[i] >= ' ' && csp.ptr[i] != ',' && csp.ptr[i] != '"');

    ImageResult img;
    Str why;
    for (int p = AI_IMAGE_GEMINI; p <= AI_IMAGE_OPENAI; p++) {
        if (image_gen_parse((AiImageProvider)p, 200, in, a, &img, &why))
            ASSERT(img.mime && img.bytes.len);
        else
            ASSERT(why.len);
    }
    scratch_end(scratch);
    return 0;
}
