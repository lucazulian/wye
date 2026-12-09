// A small MCP server for the tests: JSON-RPC on stdin and stdout, one message
// per line.
//
//   fake_mcp [--noise] [--silent]
//
// Tools: "echo" (which pings the client first), "env" (the value of
// FAKE_TOKEN), "fail" (an error result), "crash" (the server exits), and one
// with a name no model would accept. The list comes in two pages.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#include <stdio.h>
#include <stdlib.h>

static void say(const char *json) {
    fputs(json, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static void respond(const JsonValue *id, Str result) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, result);
    json_end_object(&w);
    array_push(&out, 0);
    say((const char *)out.items);
    array_free(&out);
}

static void text_result(const JsonValue *id, Str text, bool is_error) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "content");
    json_begin_array(&w);
    json_begin_object(&w);
    json_key(&w, "type");
    json_write_str(&w, S("text"));
    json_key(&w, "text");
    json_write_str(&w, text);
    json_end_object(&w);
    json_end_array(&w);
    json_key(&w, "isError");
    json_write_bool(&w, is_error);
    json_end_object(&w);
    respond(id, (Str){(const char *)out.items, out.len});
    array_free(&out);
}

int main(int argc, char **argv) {
    bool noise = false, silent = false;
    for (int i = 1; i < argc; i++) {
        noise |= !strcmp(argv[i], "--noise");
        silent |= !strcmp(argv[i], "--silent");
    }
    if (noise) say("fake_mcp starting up (this line is not JSON)");
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    Arena *arena = arena_new(0);
    while ((n = getline(&line, &cap, stdin)) > 0) {
        arena_clear(arena);
        const JsonValue *msg = json_parse(arena, (Str){line, (usize)n}, NULL);
        const JsonValue *id = json_get(msg, "id"), *params = json_get(msg, "params");
        Str method = json_str(json_get(msg, "method"), S(""));
        if (!msg || silent) continue;
        if (str_eq(method, S("initialize"))) {
            if (!json_str(json_get(params, "protocolVersion"), S("")).len) exit(3);
            respond(id, S("{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{\"tools\":{}},"
                          "\"serverInfo\":{\"name\":\"fake\",\"version\":\"1\"}}"));
        } else if (str_eq(method, S("tools/list"))) {
            if (noise) say("[log] listing tools");
            if (!json_get(params, "cursor"))
                respond(id,
                        S("{\"tools\":[{\"name\":\"echo\",\"description\":\"Says it back.\","
                          "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"text\":{\"type\":"
                          "\"string\"}},\"required\":[\"text\"]}},{\"name\":\"env\","
                          "\"description\":\"A variable.\",\"inputSchema\":{\"type\":\"object\"}}],"
                          "\"nextCursor\":\"page-2\"}"));
            else
                respond(id,
                        S("{\"tools\":[{\"name\":\"has space/and.dots\",\"description\":\"Odd.\","
                          "\"inputSchema\":{\"type\":\"object\"}},{\"name\":\"fail\","
                          "\"inputSchema\":{\"type\":\"object\"}},{\"name\":\"crash\","
                          "\"inputSchema\":{\"type\":\"object\"}},{\"name\":\"\"},"
                          "{\"name\":\"bad schema\",\"inputSchema\":7}]}"));
        } else if (str_eq(method, S("tools/call"))) {
            Str name = json_str(json_get(params, "name"), S(""));
            const JsonValue *args = json_get(params, "arguments");
            if (str_eq(name, S("echo"))) {
                say("{\"jsonrpc\":\"2.0\",\"id\":\"srv-1\",\"method\":\"ping\"}");
                text_result(
                    id,
                    str_fmt(arena, "echo: %.*s", STR_ARG(json_str(json_get(args, "text"), S("")))),
                    false);
            } else if (str_eq(name, S("env"))) {
                const char *v = getenv("FAKE_TOKEN");
                text_result(id, str_from_cstr(v ? v : "(unset)"), false);
            } else if (str_eq(name, S("fail"))) {
                text_result(id, S("it did not work"), true);
            } else if (str_eq(name, S("crash"))) {
                exit(1);
            } else {
                say(str_cstr(arena, str_fmt(arena,
                                            "{\"jsonrpc\":\"2.0\",\"id\":%lld,\"error\":{\"code\":"
                                            "-32602,\"message\":\"unknown tool\"}}",
                                            (long long)json_int(id, 0))));
            }
        }
    }
    return 0;
}
