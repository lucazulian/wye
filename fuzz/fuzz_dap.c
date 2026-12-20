// Everything a debug adapter can send, and the files the debugger reads.
//  - arbitrary bytes as the adapter's stream never crash the client;
//  - an adapter that answers every request with JSON of its own invention
//    (the right shape, the wrong shape, absurd numbers, lists without end)
//    leaves the session within its limits, and everything the client writes
//    back is a well-formed message;
//  - debug.json and the file of kept breakpoints take any text.
#include "base/json.h"
#include "base/utf8.h"
#include "debug/dap.h"
#include "language/rpc.h"

#include <stdio.h>

typedef struct Input {
    const u8 *data;
    usize size, pos;
} Input;

static u8 next(Input *in) {
    return in->pos < in->size ? in->data[in->pos++] : 0;
}

static const char *const k_keys[] = {
    "threads",
    "id",
    "name",
    "stackFrames",
    "source",
    "path",
    "line",
    "column",
    "scopes",
    "variables",
    "value",
    "type",
    "variablesReference",
    "expensive",
    "result",
    "breakpoints",
    "verified",
    "reason",
    "description",
    "text",
    "threadId",
    "exitCode",
    "output",
    "category",
    "breakpoint",
    "sourceReference",
    "error",
    "format",
    "supportsConfigurationDoneRequest",
    "exceptionBreakpointFilters",
    "filter",
    "default",
    "args",
    "env",
    "cwd",
    "title",
    "message",
    "instructions",
    "address",
    "instruction",
    "instructionBytes",
    "symbol",
    "instructionPointerReference",
    "dataId",
    "accessTypes",
    "configuration",
    "request",
};

static const char *const k_strings[] = {
    "main",
    "/tmp/a.c",
    "relative.c",
    "",
    "stdout",
    "telemetry",
    "breakpoint",
    "step",
    "Locals",
    "x",
    "\\u0000",
    "\\n\\n",
    "é€😀",
    "a=b",
    "0x1000",
    "0x",
    "18446744073709551616",
    "launch",
    "attach",
};

static const char *const k_events[] = {
    "initialized", "stopped", "continued", "exited", "terminated", "output",
    "breakpoint",  "thread",  "process",   "module", "",
};

static void text(ByteBuf *out, const char *s) {
    array_append(out, (const u8 *)s, strlen(s));
}

// A JSON value made of the words adapters use, as the input dictates.
static void value(Input *in, ByteBuf *out, u32 depth) {
    u8 b = next(in);
    char number[48];
    switch (depth > 5 ? 2 + b % 5 : b % 8) {
    case 0:
    case 7: {
        text(out, "{");
        u32 n = next(in) % 7;
        for (u32 i = 0; i < n; i++) {
            if (i) text(out, ",");
            text(out, "\"");
            text(out, k_keys[next(in) % ARRAY_LEN(k_keys)]);
            text(out, "\":");
            value(in, out, depth + 1);
        }
        text(out, "}");
        break;
    }
    case 1: {
        text(out, "[");
        u32 n = next(in) % 6;
        // Now and then a list longer than the client keeps.
        if (n == 5 && next(in) % 16 == 0) n = 2500;
        usize start = out->len;
        for (u32 i = 0; i < n && out->len < MB(1); i++) {
            if (i) text(out, ",");
            if (i > 6) { // the same item over and over
                usize len = out->len - start - 1;
                array_reserve(out, out->len + len);
                memcpy(out->items + out->len, out->items + start, len);
                out->len += len;
                start = out->len - len;
                continue;
            }
            start = out->len;
            value(in, out, depth + 1);
        }
        text(out, "]");
        break;
    }
    case 2:
        snprintf(number, sizeof number, "%d", (int)next(in) - 3);
        text(out, number);
        break;
    case 3: {
        static const char *const odd[] = {"1e300", "-9223372036854775808", "4294967296",
                                          "0.5",   "99999999999999999999", "-1"};
        text(out, odd[next(in) % ARRAY_LEN(odd)]);
        break;
    }
    case 4:
        text(out, "\"");
        text(out, k_strings[next(in) % ARRAY_LEN(k_strings)]);
        text(out, "\"");
        break;
    case 5:
        text(out, next(in) % 2 ? "true" : "false");
        break;
    default:
        text(out, "null");
    }
}

// A member as adapters write it, or now and then anything at all.
static void member(Input *in, ByteBuf *out, const char *key) {
    char number[32];
    text(out, "\"");
    text(out, key);
    text(out, "\":");
    u8 b = next(in);
    if (b % 8 == 0) {
        value(in, out, 4);
    } else if (!strcmp(key, "source")) {
        text(out, b % 3 ? "{\"path\":\"/tmp/a.c\"}" : "{\"path\":\"x\",\"sourceReference\":4}");
    } else if (!strcmp(key, "verified") || !strcmp(key, "expensive")) {
        text(out, b % 2 ? "true" : "false");
    } else if (!strcmp(key, "id") || !strcmp(key, "line") || !strcmp(key, "variablesReference")) {
        snprintf(number, sizeof number, "%d", b % 5);
        text(out, number);
    } else {
        text(out, "\"");
        text(out, k_strings[b % ARRAY_LEN(k_strings)]);
        text(out, "\"");
    }
}

// The body an adapter would answer a request with: a list under `list` of
// objects with the members named in `keys` (separated by spaces).
static void shaped(Input *in, ByteBuf *out, const char *list, const char *keys) {
    text(out, "{\"");
    text(out, list);
    text(out, "\":[");
    u32 n = next(in) % 5;
    if (n == 4 && next(in) % 8 == 0) n = 2500;
    for (u32 i = 0; i < n; i++) {
        text(out, i ? ",{" : "{");
        for (const char *k = keys; *k;) {
            char key[32];
            usize len = strcspn(k, " ");
            snprintf(key, sizeof key, "%.*s", (int)len, k);
            if (k != keys) text(out, ",");
            member(in, out, key);
            k += len + (k[len] == ' ');
        }
        text(out, "}");
    }
    text(out, "]}");
}

static void body_for(Input *in, ByteBuf *out, Str command) {
    if (next(in) % 4 == 0)
        value(in, out, 0);
    else if (str_eq(command, S("threads")))
        shaped(in, out, "threads", "id name");
    else if (str_eq(command, S("stackTrace")))
        shaped(in, out, "stackFrames", "id name line source instructionPointerReference");
    else if (str_eq(command, S("disassemble")))
        shaped(in, out, "instructions", "address instructionBytes instruction symbol");
    else if (str_eq(command, S("setFunctionBreakpoints")) ||
             str_eq(command, S("setDataBreakpoints")))
        shaped(in, out, "breakpoints", "id verified");
    else if (str_eq(command, S("dataBreakpointInfo")))
        text(out, next(in) % 2 ? "{\"dataId\":\"x@1\",\"description\":\"x\"}"
                               : "{\"dataId\":null,\"description\":\"no\"}");
    else if (str_eq(command, S("setVariable")))
        text(out, "{\"value\":\"8\",\"variablesReference\":2}");
    else if (str_eq(command, S("scopes")))
        shaped(in, out, "scopes", "name variablesReference expensive");
    else if (str_eq(command, S("variables")))
        shaped(in, out, "variables", "name value type variablesReference");
    else if (str_eq(command, S("setBreakpoints")))
        shaped(in, out, "breakpoints", "id verified line");
    else if (str_eq(command, S("evaluate")))
        text(out, "{\"result\":\"7\",\"variablesReference\":0}");
    else
        value(in, out, 0);
}

static void feed(DapSession *s, const ByteBuf *body) {
    ByteBuf framed = {0};
    rpc_frame(&framed, (Str){(const char *)body->items, body->len});
    dap_feed(s, (Str){(const char *)framed.items, framed.len});
    array_free(&framed);
    dap_poll(s);
}

static void check_text(const char *s) {
    ASSERT(s != NULL);
    usize n = strlen(s);
    ASSERT(n <= DAP_MAX_TEXT && utf8_valid((Str){s, n}));
}

static void check_session(DapSession *s) {
    ASSERT(dap_thread_count(s) <= DAP_MAX_THREADS);
    ASSERT(dap_frame_count(s) <= DAP_MAX_FRAMES);
    ASSERT(dap_var_count(s) <= DAP_MAX_VARS + 64);
    ASSERT(dap_watch_count(s) <= DAP_MAX_WATCHES);
    ASSERT(dap_break_file_count(s) <= DAP_MAX_BREAK_FILES);
    ASSERT(utf8_valid(str_from_cstr(dap_status(s))));
    ASSERT(utf8_valid(str_from_cstr(dap_stop_reason(s))));
    ASSERT(utf8_valid(str_from_cstr(dap_stop_text(s))));
    for (u32 i = 0; i < dap_thread_count(s); i++) check_text(dap_thread(s, i).name);
    for (u32 i = 0; i < dap_frame_count(s); i++) {
        check_text(dap_frame(s, i).name);
        check_text(dap_frame(s, i).path);
    }
    u32 depth = 0;
    for (u32 i = 0; i < dap_var_count(s); i++) {
        DapVar v = dap_var(s, i);
        check_text(v.name);
        check_text(v.value);
        check_text(v.type);
        ASSERT(v.depth <= depth + 1); // a tree in order
        ASSERT(!v.expanded || v.parent);
        depth = v.depth;
    }
    for (u32 i = 0; i < dap_watch_count(s); i++) {
        check_text(dap_watch(s, i).expr);
        check_text(dap_watch(s, i).value);
    }
    for (u32 i = 0; i < dap_instruction_count(s); i++) {
        DapInstruction in = dap_instruction(s, i);
        check_text(in.address);
        check_text(in.bytes);
        check_text(in.text);
        check_text(in.symbol);
    }
    ASSERT(dap_func_break_count(s) <= DAP_MAX_BREAKS && dap_data_break_count(s) <= DAP_MAX_BREAKS);
    for (u32 i = 0; i < dap_func_break_count(s); i++) check_text(dap_func_break(s, i).name);
    for (u32 i = 0; i < dap_data_break_count(s); i++) check_text(dap_data_break(s, i).description);
    ASSERT(dap_session_count(s) >= 1 && dap_session_count(s) <= 9);
    ASSERT(dap_session_focus(s) < dap_session_count(s));
    for (u32 i = 0; i < dap_session_count(s); i++) check_text(dap_session_name(s, i));
    if (dap_state(s) == DAP_OFF && dap_session_focus(s) == 0)
        ASSERT(!dap_frame_count(s) && !dap_var_count(s));
}

static u32 g_answers;
static void on_answer(void *user, bool ok, Str result) {
    UNUSED(user);
    UNUSED(ok);
    ASSERT(utf8_valid(result));
    g_answers++;
}

static void on_output(void *user, const char *category, Str output) {
    UNUSED(user);
    ASSERT(category && utf8_valid(output));
}

static bool on_terminal(void *user, const DapTerminal *t) {
    UNUSED(user);
    ASSERT(t->argv[0] && t->title && t->cwd);
    for (char **e = t->env; *e; e++) ASSERT(strchr(*e, '=') != NULL);
    return true;
}

// What the person may do at any moment.
static void act(DapSession *s, Input *in) {
    u8 b = next(in);
    u32 n = next(in);
    switch (b % 32) {
    case 0:
        dap_continue(s);
        break;
    case 1:
        dap_step_over(s);
        break;
    case 2:
        dap_step_in(s);
        break;
    case 3:
        dap_step_out(s);
        break;
    case 4:
        dap_pause(s);
        break;
    case 5:
        dap_select_frame(s, n);
        break;
    case 6:
        dap_select_thread(s, dap_thread(s, n).id);
        break;
    case 7:
    case 8:
    case 9:
        dap_var_toggle(s, n % (dap_var_count(s) + 1));
        break;
    case 10:
        dap_watch_add(s, S("a + b"));
        break;
    case 11:
        dap_watch_remove(s, n);
        break;
    case 12:
        dap_evaluate(s, S("x"), on_answer, NULL);
        break;
    case 13:
        dap_break_toggle(s, n % 2 ? "/tmp/a.c" : "/tmp/b.c", n % 9);
        break;
    case 14:
        dap_run_to(s, "/tmp/a.c", n);
        break;
    case 15:
        dap_breaks_clear(s);
        break;
    case 16:
        if (n % 8 == 0) dap_stop(s);
        break;
    case 17: {
        DapBreakSettings settings = {n % 2 ? S("x > 1") : S(""), n % 3 ? S("") : S(">= 2"),
                                     n % 5 ? S("") : S("x is {x}")};
        dap_break_set(s, "/tmp/a.c", n % 9, &settings);
        break;
    }
    case 18:
        dap_func_break_add(s, n % 2 ? S("main") : S("inner"), NULL);
        break;
    case 19:
        dap_func_break_remove(s, n % 3);
        break;
    case 20:
        dap_data_break_add(s, n % (dap_var_count(s) + 1), on_answer, NULL);
        break;
    case 21:
        dap_data_break_remove(s, n % 3);
        break;
    case 22:
        dap_var_set(s, n % (dap_var_count(s) + 1), S("8"), on_answer, NULL);
        break;
    case 23:
        dap_evaluate_hover(s, S("x"), on_answer, NULL);
        break;
    case 24:
        dap_disassemble(s);
        break;
    case 25:
        dap_step_by_instruction(s, n % 2);
        break;
    case 26:
        dap_session_select(s, n % (dap_session_count(s) + 1));
        break;
    default:
        break;
    }
}

// Answers what the client has sent, each request with a body of the input's
// making, and checks that the client writes proper messages.
static void answer_all(DapSession *s, Input *in, Arena *arena) {
    ByteBuf sent = {0};
    dap_take_sent(s, &sent);
    usize pos = 0;
    Str body;
    int got;
    while ((got = rpc_next(&sent, &pos, &body)) > 0) {
        const JsonValue *v = json_parse(arena, body, NULL);
        ASSERT(v && v->type == JSON_OBJECT);
        Str type = json_str(json_get(v, "type"), S(""));
        ASSERT(str_eq(type, S("request")) || str_eq(type, S("response")));
        if (!str_eq(type, S("request"))) continue;
        ASSERT(json_get(v, "command") && json_get(v, "arguments"));
        u8 how = next(in);
        if (how % 16 == 0) continue; // never answered
        ByteBuf reply = {0};
        char head[128];
        snprintf(head, sizeof head,
                 "{\"type\":\"response\",\"request_seq\":%lld,\"success\":%s,\"body\":",
                 (long long)json_int(json_get(v, "seq"), 0), how % 8 == 1 ? "false" : "true");
        text(&reply, head);
        body_for(in, &reply, json_str(json_get(v, "command"), S("")));
        text(&reply, "}");
        feed(s, &reply);
        array_free(&reply);
    }
    ASSERT(got == 0 && pos == sent.len);
    array_free(&sent);
}

static void check_adapter(Input *in, Arena *arena) {
    DapSession *s = dap_new((DapHost){.output = on_output, .run_in_terminal = on_terminal});
    Buffer *buf = buf_new(1, S("one\ntwo\nthree\nfour\nfive\n"));
    dap_breaks_attach(s, "/tmp/a.c", buf);
    dap_break_toggle(s, "/tmp/a.c", 2);
    DapLaunch launch = {.adapter = "fuzz", .arguments = S("{\"program\":\"/tmp/a\"}")};
    dap_start_detached(s, &launch);
    // Most runs get as far as a stop, where the interesting answers are.
    bool friendly = next(in) % 4 != 0;
    if (friendly) {
        ByteBuf m = {0};
        text(&m,
             "{\"type\":\"response\",\"request_seq\":1,\"success\":true,"
             "\"body\":{\"supportsConfigurationDoneRequest\":true,"
             "\"supportsConditionalBreakpoints\":true,\"supportsHitConditionalBreakpoints\":true,"
             "\"supportsLogPoints\":true,\"supportsFunctionBreakpoints\":true,"
             "\"supportsDataBreakpoints\":true,\"supportsSetVariable\":true,"
             "\"supportsEvaluateForHovers\":true,\"supportsDisassembleRequest\":true,"
             "\"supportsSteppingGranularity\":true}}");
        feed(s, &m);
        array_clear(&m);
        text(&m, "{\"type\":\"event\",\"event\":\"initialized\"}");
        feed(s, &m);
        array_clear(&m);
        text(&m, "{\"type\":\"event\",\"event\":\"stopped\","
                 "\"body\":{\"reason\":\"step\",\"threadId\":1}}");
        feed(s, &m);
        array_free(&m);
    }
    for (u32 round = 0; round < 24 && in->pos < in->size; round++) {
        u8 b = next(in);
        if (b % 4 == 0) {
            ByteBuf m = {0};
            text(&m, b % 8 ? "{\"type\":\"event\",\"event\":\""
                           : "{\"type\":\"request\",\"seq\":7,\"command\":\"");
            u8 which = next(in);
            text(&m, b % 8            ? k_events[which % ARRAY_LEN(k_events)]
                     : which % 3 == 0 ? "runInTerminal"
                     : which % 3 == 1 ? "startDebugging"
                                      : "other");
            text(&m, b % 8 ? "\",\"body\":" : "\",\"arguments\":");
            value(in, &m, 0);
            text(&m, "}");
            feed(s, &m);
            array_free(&m);
        } else if (b % 4 == 1) {
            if (next(in) % 4 == 0) {
                u32 at = next(in) % (buf_len(buf) + 1);
                buf_edit(buf, at, MIN(at + next(in) % 4, buf_len(buf)),
                         next(in) % 2 ? S("\n") : S("x"));
            }
            act(s, in);
        }
        answer_all(s, in, arena);
        check_session(s);
        if (dap_state(s) == DAP_OFF && next(in) % 2) dap_start_detached(s, &launch);
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 *rows;
    u32 n = dap_break_rows(s, "/tmp/a.c", scratch.arena, &rows);
    for (u32 i = 1; i < n; i++) ASSERT(rows[i - 1] < rows[i]);
    scratch_end(scratch);
    ByteBuf saved = {0};
    dap_save(s, &saved);
    ASSERT(json_parse(arena, (Str){(const char *)saved.items, saved.len}, NULL) != NULL);
    array_free(&saved);
    dap_breaks_detach(s, "/tmp/a.c");
    buf_free(buf);
    dap_free(s); // answers everything still asked
}

static void check_stream(Str bytes) {
    DapSession *s = dap_new((DapHost){.output = on_output});
    DapLaunch launch = {.arguments = bytes}; // not JSON, most of the time
    dap_start_detached(s, &launch);
    for (usize at = 0; at < bytes.len;) {
        usize n = MIN(bytes.len - at, 1 + (usize)(u8)bytes.ptr[at] % 61);
        dap_feed(s, str_sub(bytes, at, at + n));
        dap_poll(s);
        at += n;
    }
    check_session(s);
    // The same bytes as the body of one framed message.
    if (dap_state(s) == DAP_OFF) dap_start_detached(s, &launch);
    ByteBuf framed = {0};
    rpc_frame(&framed, bytes);
    dap_feed(s, (Str){(const char *)framed.items, framed.len});
    array_free(&framed);
    dap_poll(s);
    check_session(s);
    dap_free(s);
}

static void check_files(Str bytes, Arena *arena) {
    DapConfigs configs = {0};
    Str error = {0};
    if (dap_configs_load(&configs, bytes, true, arena, &error)) {
        for (usize i = 0; i < configs.len; i++) {
            const DapConfig *c = &configs.items[i];
            ASSERT(utf8_valid(c->label) && utf8_valid(c->adapter));
            Str args = dap_launch_arguments(c, "/the/root", arena);
            const JsonValue *v = json_parse(arena, args, NULL);
            ASSERT(v && v->type == JSON_OBJECT && json_get(v, "cwd"));
            ASSERT(!json_get(v, "label") && !json_get(v, "command"));
            Str why = {0};
            // Only a command of the configuration's own: nothing is looked up or run.
            if (c->command.len && c->command.items[0].len && c->command.items[0].ptr[0] == '/') {
                char **argv = dap_adapter_command(c, arena, &why);
                ASSERT(argv && argv[0]);
            }
        }
    }
    dap_configs_free(&configs);
    DapSession *s = dap_new((DapHost){0});
    dap_load(s, bytes);
    check_session(s);
    ByteBuf saved = {0};
    dap_save(s, &saved);
    DapSession *again = dap_new((DapHost){0});
    ASSERT(dap_load(again, (Str){(const char *)saved.items, saved.len}));
    ASSERT(dap_break_file_count(again) == dap_break_file_count(s));
    array_free(&saved);
    dap_free(again);
    dap_free(s);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str bytes = {(const char *)data, size};
    Input in = {data, size, 0};
    switch (next(&in) % 4) {
    case 0:
        check_stream(bytes);
        break;
    case 1:
        check_files(bytes, arena);
        break;
    default:
        check_adapter(&in, arena);
    }
    // A generated value as a file, too: the shapes the readers look for.
    if (size > 2 && data[1] % 4 == 0) {
        Input again = {data, size, 2};
        ByteBuf json = {0};
        value(&again, &json, 0);
        check_files((Str){(const char *)json.items, json.len}, arena);
        array_free(&json);
    }
    arena_free(arena);
    return 0;
}
