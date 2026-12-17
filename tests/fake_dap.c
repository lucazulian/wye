// A small debug adapter for the tests. The "program" it debugs is the file
// named by the launch request: it runs its lines one after the other, from
// the first to the last ("lines", 10 unless told), and stops at breakpoints.
//
// Line 5 calls a function: "step in" there goes to a frame named "inner" for
// one step. The locals are `counter` (the current line), `name`, `point`
// (with members x and y, y having members of its own) and `big` (3000
// members). "counter", "counter * 2" and "name" can be evaluated; anything
// else is an error.
//
// The member "fake" of the launch request asks for misbehaviour:
//   "crash"     exit without a word at the first "continue"
//   "garbage"   write bytes that are no message at the first "continue"
//   "segv"      stop with an exception at the last line instead of exiting
//   "loop"      "continue" runs for ever, until "pause"
//   "terminal"  ask the client to run the program in a terminal first
//   "refuse"    fail the launch request
#include "base/json.h"
#include "language/rpc.h"

#include "fake_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static Arena *g_arena;
static i64 g_seq;
static char g_program[4096];
static char g_fake[32];
static u32 g_lines = 10, g_line = 1; // from 1, as on the wire
static bool g_inner, g_looping, g_entry;
static U32Array g_breaks; // lines, in the program's file
static i64 g_next_id = 1;

static void send_json(Str body) {
    ByteBuf out = {0};
    rpc_frame(&out, body);
    for (usize pos = 0; pos < out.len;) {
        ssize_t n = write(1, out.items + pos, out.len - pos);
        if (n <= 0) exit(1);
        pos += (usize)n;
    }
    array_free(&out);
}

static void event(const char *name, Str body) {
    send_json(str_fmt(g_arena, "{\"seq\":%lld,\"type\":\"event\",\"event\":\"%s\",\"body\":%.*s}",
                      (long long)++g_seq, name, STR_ARG(body)));
}

static void reply(const JsonValue *req, Str body) {
    send_json(str_fmt(g_arena,
                      "{\"seq\":%lld,\"type\":\"response\",\"request_seq\":%lld,\"success\":true,"
                      "\"command\":\"%.*s\",\"body\":%.*s}",
                      (long long)++g_seq, (long long)json_int(json_get(req, "seq"), 0),
                      STR_ARG(json_str(json_get(req, "command"), S(""))), STR_ARG(body)));
}

static void refuse(const JsonValue *req, const char *why) {
    send_json(str_fmt(g_arena,
                      "{\"seq\":%lld,\"type\":\"response\",\"request_seq\":%lld,\"success\":false,"
                      "\"command\":\"%.*s\",\"message\":\"%s\"}",
                      (long long)++g_seq, (long long)json_int(json_get(req, "seq"), 0),
                      STR_ARG(json_str(json_get(req, "command"), S(""))), why));
}

static Str quoted(Str s) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, s);
    Str out = str_dup(g_arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

static bool fake(const char *what) {
    return !strcmp(g_fake, what);
}

static void stopped(const char *reason, const char *description) {
    event("stopped", str_fmt(g_arena,
                             "{\"reason\":\"%s\",\"description\":\"%s\",\"threadId\":1,"
                             "\"allThreadsStopped\":true}",
                             reason, description));
}

static bool at_break(void) {
    for (usize i = 0; i < g_breaks.len; i++)
        if (g_breaks.items[i] == g_line) return true;
    return false;
}

static void finish(void) {
    if (fake("segv")) {
        g_line = g_lines;
        stopped("exception", "EXC_BAD_ACCESS (code=1, address=0x0)");
        return;
    }
    event("output", S("{\"category\":\"stdout\",\"output\":\"the program is done\\n\"}"));
    event("exited", S("{\"exitCode\":3}"));
    event("terminated", S("{}"));
}

// Runs until the next breakpoint or the end.
static void run(bool first) {
    g_inner = false;
    if (fake("loop")) {
        g_looping = true;
        return;
    }
    for (g_line += first ? 0 : 1; g_line <= g_lines; g_line++) {
        if (!at_break()) continue;
        stopped("breakpoint", "breakpoint 1.1");
        return;
    }
    finish();
}

static void step(void) {
    g_inner = false;
    if (++g_line > g_lines)
        finish();
    else
        stopped("step", "");
}

static Str variables(i64 ref) {
    if (ref == 1)
        return str_fmt(g_arena,
                       "{\"variables\":["
                       "{\"name\":\"counter\",\"value\":\"%u\",\"type\":\"int\","
                       "\"variablesReference\":0},"
                       "{\"name\":\"name\",\"value\":\"\\\"wye\\\"\",\"type\":\"const char *\","
                       "\"variablesReference\":0},"
                       "{\"name\":\"point\",\"value\":\"{...}\",\"type\":\"Point\","
                       "\"variablesReference\":2},"
                       "{\"name\":\"big\",\"value\":\"int[3000]\",\"type\":\"int[3000]\","
                       "\"variablesReference\":3}]}",
                       g_line);
    if (ref == 2)
        return str_fmt(
            g_arena,
            "{\"variables\":["
            "{\"name\":\"x\",\"value\":\"%u\",\"type\":\"int\",\"variablesReference\":0},"
            "{\"name\":\"y\",\"value\":\"{...}\",\"type\":\"Inner\","
            "\"variablesReference\":5}]}",
            g_line * 10);
    if (ref == 5)
        return S("{\"variables\":[{\"name\":\"deep\",\"value\":\"42\",\"type\":\"int\","
                 "\"variablesReference\":0}]}");
    if (ref == 3) {
        ByteBuf b = {0};
        array_append(&b, (const u8 *)"{\"variables\":[", 14);
        for (int i = 0; i < 3000; i++) {
            char item[96];
            int n = snprintf(item, sizeof item,
                             "%s{\"name\":\"[%d]\",\"value\":\"%d\",\"variablesReference\":0}",
                             i ? "," : "", i, i * i);
            array_append(&b, (const u8 *)item, (usize)n);
        }
        array_append(&b, (const u8 *)"]}", 2);
        Str out = str_dup(g_arena, (Str){(const char *)b.items, b.len});
        array_free(&b);
        return out;
    }
    if (ref == 4)
        return S("{\"variables\":[{\"name\":\"g_total\",\"value\":\"7\",\"type\":\"int\","
                 "\"variablesReference\":0}]}");
    return S("{\"variables\":[]}");
}

static void on_request(const JsonValue *req) {
    Str command = json_str(json_get(req, "command"), S(""));
    const JsonValue *args = json_get(req, "arguments");
    if (str_eq(command, S("initialize"))) {
        // The client must say how it counts lines.
        if (!json_bool(json_get(args, "linesStartAt1"), false)) exit(3);
        reply(req, S("{\"supportsConfigurationDoneRequest\":true,\"supportsClipboardContext\":true,"
                     "\"exceptionBreakpointFilters\":["
                     "{\"filter\":\"crash\",\"label\":\"Crashes\",\"default\":true},"
                     "{\"filter\":\"throw\",\"label\":\"Throws\",\"default\":false}]}"));
    } else if (str_eq(command, S("launch")) || str_eq(command, S("attach"))) {
        snprintf(g_program, sizeof g_program, "%.*s",
                 STR_ARG(json_str(json_get(args, "program"), S("/nowhere/program.c"))));
        snprintf(g_fake, sizeof g_fake, "%.*s", STR_ARG(json_str(json_get(args, "fake"), S(""))));
        g_lines = (u32)json_int(json_get(args, "lines"), 10);
        g_entry = json_bool(json_get(args, "stopOnEntry"), false);
        if (fake("refuse")) {
            refuse(req, "no such program");
            return;
        }
        if (fake("terminal"))
            send_json(str_fmt(g_arena,
                              "{\"seq\":%lld,\"type\":\"request\",\"command\":\"runInTerminal\","
                              "\"arguments\":{\"kind\":\"integrated\",\"title\":\"program\","
                              "\"cwd\":%.*s,\"args\":[\"/bin/echo\",\"in the terminal\"],"
                              "\"env\":{\"FAKE\":\"1\",\"GONE\":null}}}",
                              (long long)++g_seq,
                              STR_ARG(quoted(json_str(json_get(args, "cwd"), S("/"))))));
        reply(req, S("{}"));
        event("initialized", S("{}"));
        event("output", S("{\"category\":\"telemetry\",\"output\":\"never shown\"}"));
        event("output",
              str_fmt(g_arena, "{\"category\":\"console\",\"output\":\"fake adapter: %s\\n\"}",
                      str_eq(command, S("attach")) ? "attached" : "launched"));
    } else if (str_eq(command, S("setBreakpoints"))) {
        Str path = json_str(json_path(args, "source.path"), S(""));
        const JsonValue *list = json_get(args, "breakpoints");
        bool ours = str_eq(path, str_from_cstr(g_program));
        if (ours) array_clear(&g_breaks);
        Str body = S("{\"breakpoints\":[");
        for (u32 i = 0; list && i < list->item_count; i++) {
            i64 line = json_int(json_get(list->items[i], "line"), 0);
            if (line < 1) exit(4); // a client bug
            bool ok = ours && line <= (i64)g_lines;
            if (ok) array_push(&g_breaks, (u32)line);
            body = str_fmt(g_arena, "%.*s%s{\"id\":%lld,\"verified\":%s,\"line\":%lld}",
                           STR_ARG(body), i ? "," : "", (long long)g_next_id++,
                           ok ? "true" : "false", (long long)line);
        }
        reply(req, str_fmt(g_arena, "%.*s]}", STR_ARG(body)));
    } else if (str_eq(command, S("setExceptionBreakpoints"))) {
        // Only the filter that is on by default is expected.
        const JsonValue *filters = json_get(args, "filters");
        if (!filters || filters->item_count != 1 ||
            !str_eq(json_str(filters->items[0], S("")), S("crash")))
            exit(5);
        reply(req, S("{}"));
    } else if (str_eq(command, S("configurationDone"))) {
        reply(req, S("{}"));
        event("output", S("{\"category\":\"stdout\",\"output\":\"hello from the program\\n\"}"));
        if (g_entry)
            stopped("entry", "");
        else
            run(true);
    } else if (str_eq(command, S("threads"))) {
        reply(req,
              S("{\"threads\":[{\"id\":1,\"name\":\"main\"},{\"id\":2,\"name\":\"worker\"}]}"));
    } else if (str_eq(command, S("stackTrace"))) {
        i64 thread = json_int(json_get(args, "threadId"), 0);
        Str source = str_fmt(g_arena, "{\"name\":\"program\",\"path\":%.*s}",
                             STR_ARG(quoted(str_from_cstr(g_program))));
        if (thread == 2)
            reply(req, S("{\"stackFrames\":[{\"id\":900,\"name\":\"__wait\",\"line\":0,"
                         "\"column\":0}],\"totalFrames\":1}"));
        else if (g_inner)
            reply(req, str_fmt(g_arena,
                               "{\"stackFrames\":["
                               "{\"id\":201,\"name\":\"inner\",\"line\":2,\"column\":1,"
                               "\"source\":%.*s},"
                               "{\"id\":%u,\"name\":\"main\",\"line\":%u,\"column\":1,"
                               "\"source\":%.*s}]}",
                               STR_ARG(source), 100 + g_line, g_line, STR_ARG(source)));
        else if (fake("segv") && g_line == g_lines)
            // A crash seen from inside a library: the first frame has no file.
            reply(req, str_fmt(g_arena,
                               "{\"stackFrames\":["
                               "{\"id\":300,\"name\":\"__memset\",\"line\":0,\"column\":0},"
                               "{\"id\":%u,\"name\":\"main\",\"line\":%u,\"column\":1,"
                               "\"source\":%.*s}]}",
                               100 + g_line, g_line, STR_ARG(source)));
        else
            reply(req, str_fmt(g_arena,
                               "{\"stackFrames\":[{\"id\":%u,\"name\":\"main\",\"line\":%u,"
                               "\"column\":1,\"source\":%.*s}]}",
                               100 + g_line, g_line, STR_ARG(source)));
    } else if (str_eq(command, S("scopes"))) {
        reply(req, S("{\"scopes\":["
                     "{\"name\":\"Locals\",\"variablesReference\":1,\"expensive\":false},"
                     "{\"name\":\"Globals\",\"variablesReference\":4,\"expensive\":true}]}"));
    } else if (str_eq(command, S("variables"))) {
        reply(req, variables(json_int(json_get(args, "variablesReference"), 0)));
    } else if (str_eq(command, S("evaluate"))) {
        Str expr = json_str(json_get(args, "expression"), S(""));
        FakeTableAsk ask;
        // As adapters do, a long value is whole only for the clipboard.
        bool whole = str_eq(json_str(json_get(args, "context"), S("")), S("clipboard"));
        if (str_eq(expr, S("long"))) {
            char *z = arena_push(g_arena, 100001, 1);
            memset(z, 'z', 100000);
            z[100000] = 0;
            reply(req, str_fmt(g_arena, "{\"result\":\"%.*s%s\",\"variablesReference\":0}",
                               whole ? 100000 : 100, z, whole ? "" : "..."));
        } else if (fake_table_ask(expr, &ask)) {
            // As a debugger shows a string: in single quotes, its backslashes doubled. `big`
            // is the table; anything else is not one.
            Str page = str_eq(ask.name, S("big"))
                           ? fake_table_page(g_arena, &ask, 450)
                           : fake_table_error(
                                 g_arena, "TypeError: a value of type int is not a table", S(""));
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            json_begin_object(&w);
            json_key(&w, "result");
            Str shown = str_fmt(g_arena, "'%.*s'", STR_ARG(page));
            if (!whole) shown = str_fmt(g_arena, "%.*s...", (int)MIN(shown.len, 100), shown.ptr);
            json_write_str(&w, shown);
            json_key(&w, "variablesReference");
            json_write_int(&w, 0);
            json_end_object(&w);
            reply(req, str_dup(g_arena, (Str){(char *)b.items, b.len}));
            array_free(&b);
        } else if (str_eq(expr, S("counter")))
            reply(req, str_fmt(g_arena, "{\"result\":\"%u\",\"variablesReference\":0}", g_line));
        else if (str_eq(expr, S("counter * 2")))
            reply(req,
                  str_fmt(g_arena, "{\"result\":\"%u\",\"variablesReference\":0}", g_line * 2));
        else if (str_eq(expr, S("name")))
            reply(req, S("{\"result\":\"\\\"wye\\\"\",\"variablesReference\":0}"));
        else
            refuse(req, "no such thing");
    } else if (str_eq(command, S("continue"))) {
        if (fake("crash")) exit(7);
        if (fake("garbage")) {
            static const char junk[] = "Content-Length: banana\r\n\r\n{]{]{]";
            if (write(1, junk, sizeof junk - 1) < 0) exit(1);
            for (;;) pause();
        }
        reply(req, S("{\"allThreadsContinued\":true}"));
        run(false);
    } else if (str_eq(command, S("next"))) {
        reply(req, S("{}"));
        step();
    } else if (str_eq(command, S("stepIn"))) {
        reply(req, S("{}"));
        if (g_line == 5 && !g_inner) {
            g_inner = true;
            stopped("step", "");
        } else {
            step();
        }
    } else if (str_eq(command, S("stepOut"))) {
        reply(req, S("{}"));
        if (g_inner) {
            g_inner = false;
            stopped("step", "");
        } else {
            g_line = g_lines;
            step();
        }
    } else if (str_eq(command, S("pause"))) {
        reply(req, S("{}"));
        if (g_looping) {
            g_looping = false;
            g_line = 4;
            stopped("pause", "");
        }
    } else if (str_eq(command, S("disconnect")) || str_eq(command, S("terminate"))) {
        reply(req, S("{}"));
        exit(0);
    } else {
        refuse(req, "unknown request");
    }
}

int main(void) {
    g_arena = arena_new(0);
    ByteBuf in = {0};
    usize pos = 0;
    for (;;) {
        u8 chunk[4096];
        ssize_t n = read(0, chunk, sizeof chunk);
        if (n <= 0) return 0;
        array_append(&in, chunk, (usize)n);
        Str body;
        int got;
        while ((got = rpc_next(&in, &pos, &body)) > 0) {
            const JsonValue *v = json_parse(g_arena, str_dup(g_arena, body), NULL);
            if (!v) return 2;
            Str type = json_str(json_get(v, "type"), S(""));
            if (str_eq(type, S("request"))) on_request(v);
            // The answer to runInTerminal is noted for the test to see.
            if (str_eq(type, S("response")))
                event("output",
                      str_fmt(g_arena, "{\"category\":\"console\",\"output\":\"terminal: %s\\n\"}",
                              json_bool(json_get(v, "success"), false) ? "ok" : "refused"));
        }
        if (got < 0) return 2;
    }
}
