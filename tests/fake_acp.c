// A small external agent for the tests: the Agent Client Protocol on stdin and
// stdout. What it does depends on the prompt:
//   "hello"  thinks aloud, then answers in two pieces
//   "edit"   reads a.txt through the client, asks for permission, writes a.txt
//            back changed, and tries to write outside the project
//   "wait"   starts a tool and waits to be cancelled
//   "terminal" runs a command through the client's terminal, says its exit code and output
//            ("terminal env": the output comes from an environment variable it sets)
//   "plan"   sends a plan, then the same plan with a step done
//   "go to worktree" reads a file of the worktree .claude/worktrees/rec, as an agent that made
//            one with git and works there; "come back" reads a.txt of the project again
//   "expire" forgets that anybody signed in, and refuses with "authentication required"
//   "expire as codex" forgets it too, and refuses as Codex does: an internal error whose data
//            says why and marks it "unauthorized"
//   "fail"   refuses with an internal error whose data says why
// A prompt that starts with files (images, audio, resources) gets them described, then its text.
// It takes images, audio and embedded files; with --images-only, only images.
// Started with --auth FILE it wants a sign-in before it opens or loads a session: one is
// made by an "authenticate" request for "fake-login" ("fake-broken" is refused), or by FILE
// being there, which is what its terminal sign-in, a command that makes FILE, leaves.
// It says it can load sessions (unless started with --no-load): loading "sess_1" tells a
// conversation again ("hello" and its answer); any other session is refused.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Arena *g_arena;
static char g_cwd[4096];
static char g_servers[2048]; // the MCP servers the session was opened with: "name: command args"

static void say(Str json) {
    fwrite(json.ptr, 1, json.len, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static JsonWriter begin(ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    return w;
}

static void finish(JsonWriter *w, ByteBuf *out) {
    json_end_object(w);
    say((Str){(const char *)out->items, out->len});
    array_free(out);
}

static void respond(const JsonValue *id, const char *result) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, str_from_cstr(result));
    finish(&w, &out);
}

static void respond_code(const JsonValue *id, int code, const char *message) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, code);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    json_end_object(&w);
    finish(&w, &out);
}

// An internal error with its reason in data, as Codex sends; info is its codex_error_info.
static void respond_internal(const JsonValue *id, const char *message, const char *info) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, -32603);
    json_key(&w, "message");
    json_write_str(&w, S("Internal error"));
    json_key(&w, "data");
    json_begin_object(&w);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    if (info) {
        json_key(&w, "codex_error_info");
        json_write_str(&w, str_from_cstr(info));
    }
    json_end_object(&w);
    json_end_object(&w);
    finish(&w, &out);
}

static void respond_error(const JsonValue *id, const char *message) {
    respond_code(id, -32602, message);
}

static void request(i64 id, const char *method, Str params) {
    ByteBuf out = {0};
    JsonWriter w = begin(&out);
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    json_key(&w, "params");
    json_write_raw(&w, params);
    finish(&w, &out);
}

static void update(const char *json) {
    say(str_fmt(g_arena,
                "{\"jsonrpc\":\"2.0\",\"method\":\"session/update\",\"params\":{\"sessionId\":"
                "\"sess_1\",\"update\":%s}}",
                json));
}

static const JsonValue *next_message(void) {
    static char *line;
    static size_t cap;
    for (;;) {
        ssize_t n = getline(&line, &cap, stdin);
        if (n <= 0) exit(0);
        const JsonValue *msg = json_parse(g_arena, (Str){line, (usize)n}, NULL);
        if (msg) return msg;
    }
}

// Waits for the answer to a request of ours; *cancelled when told to stop meanwhile.
static const JsonValue *wait_reply(i64 id, bool *cancelled) {
    for (;;) {
        const JsonValue *msg = next_message();
        if (str_eq(json_str(json_get(msg, "method"), S("")), S("session/cancel"))) {
            *cancelled = true;
            if (id < 0) return NULL;
        } else if (!json_get(msg, "method") && json_int(json_get(msg, "id"), -1) == id) {
            return msg;
        }
    }
}

static Str file_params(const char *name, Str content, bool with_content) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "sessionId");
    json_write_str(&w, S("sess_1"));
    json_key(&w, "path");
    json_write_str(&w,
                   name[0] == '/' ? str_from_cstr(name) : str_fmt(g_arena, "%s/%s", g_cwd, name));
    if (with_content) {
        json_key(&w, "content");
        json_write_str(&w, content);
    }
    json_end_object(&w);
    Str s = str_dup(g_arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// Replaces the first `old` in a file of the project with `new`, on disk, as an agent that
// edits files by itself does.
static void edit_on_disk(const char *name, const char *old, const char *new) {
    char path[4200], text[8192];
    snprintf(path, sizeof path, "%s/%s", g_cwd, name);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    char *at = strstr(text, old);
    if (!at) return;
    f = fopen(path, "wb");
    if (!f) return;
    fwrite(text, 1, (size_t)(at - text), f);
    fputs(new, f);
    fputs(at + strlen(old), f);
    fclose(f);
}

// A tool call that reads one file of the project, by its path from the project's folder.
static void read_at(const char *call, const char *rel) {
    update(str_cstr(g_arena,
                    str_fmt(g_arena,
                            "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"%s\",\"title\":"
                            "\"Read %s\",\"kind\":\"read\",\"status\":\"completed\","
                            "\"locations\":[{\"path\":\"%s/%s\"}]}",
                            call, rel, g_cwd, rel)));
}

// A command run by the agent itself, as Claude's adapter does with Bash: only its words say
// where it goes. Asked, then done.
static void run_command_at(const char *call, const char *command) {
    ByteBuf raw = {0};
    JsonWriter w = json_writer(&raw);
    json_begin_object(&w);
    json_key(&w, "command");
    json_write_str(&w, str_from_cstr(command));
    json_end_object(&w);
    update(str_cstr(g_arena,
                    str_fmt(g_arena,
                            "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"%s\",\"title\":"
                            "\"Run a command\",\"kind\":\"execute\",\"status\":\"pending\","
                            "\"rawInput\":%.*s}",
                            call, (int)raw.len, (const char *)raw.items)));
    update(str_cstr(g_arena, str_fmt(g_arena,
                                     "{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":"
                                     "\"%s\",\"status\":\"completed\"}",
                                     call)));
    array_free(&raw);
}

static void prompt(const JsonValue *id, Str text) {
    bool cancelled = false;
    if (str_find(text, S("cd into worktree")) != STR_NPOS ||
        str_find(text, S("cd out")) != STR_NPOS) {
        bool there = str_find(text, S("cd into worktree")) != STR_NPOS;
        run_command_at(there ? "c1" : "c2",
                       there ? "git worktree add -q .claude/worktrees/rec -b rec main && "
                               "cd .claude/worktrees/rec && make test"
                             : "cd .claude/worktrees/rec/.. && cd ../.. && git status");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"ran it\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("which servers")) != STR_NPOS) {
        update(str_cstr(g_arena, str_fmt(g_arena,
                                         "{\"sessionUpdate\":\"agent_message_chunk\",\"content\":"
                                         "{\"type\":\"text\",\"text\":\"servers: %s\"}}",
                                         g_servers[0] ? g_servers : "none")));
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("go to worktree")) != STR_NPOS ||
        str_find(text, S("come back")) != STR_NPOS) {
        bool there = str_find(text, S("go to worktree")) != STR_NPOS;
        read_at(there ? "w1" : "w2", there ? ".claude/worktrees/rec/a.txt" : "a.txt");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"read it\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("on disk")) != STR_NPOS) {
        // An agent that writes files itself, as Claude's adapter does, and only says where: an
        // edit of sub/b.txt, asked first, then a call of no kind that shows a diff of a.txt.
        update(str_cstr(g_arena,
                        str_fmt(g_arena,
                                "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t7\",\"title\":"
                                "\"Edit sub/b.txt\",\"kind\":\"edit\",\"status\":\"pending\","
                                "\"locations\":[{\"path\":\"%s/sub/b.txt\"}]}",
                                g_cwd)));
        request(105, "session/request_permission",
                S("{\"sessionId\":\"sess_1\",\"toolCall\":{\"toolCallId\":\"t7\"},"
                  "\"options\":[{\"optionId\":\"allow-once\",\"name\":\"Allow once\","
                  "\"kind\":\"allow_once\"},{\"optionId\":\"reject-once\",\"name\":"
                  "\"Reject\",\"kind\":\"reject_once\"}]}"));
        wait_reply(105, &cancelled);
        edit_on_disk("sub/b.txt", "beta\n", "beta, changed on disk\n");
        update(str_cstr(g_arena, str_fmt(g_arena,
                                         "{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":"
                                         "\"t7\",\"status\":\"completed\",\"locations\":[{"
                                         "\"path\":\"%s/sub/b.txt\",\"line\":2}]}",
                                         g_cwd)));
        edit_on_disk("a.txt", "line 05\n", "line 05, changed on disk\n");
        update(str_cstr(
            g_arena, str_fmt(g_arena,
                             "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t8\",\"title\":"
                             "\"Change a.txt\",\"status\":\"completed\",\"content\":[{\"type\":"
                             "\"diff\",\"path\":\"%s/a.txt\",\"oldText\":\"line 05\",\"newText\":"
                             "\"line 05, changed on disk\"}]}",
                             g_cwd)));
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"edited on disk\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("locate")) != STR_NPOS) {
        // Where it says it is: a line of a file of the project, then a file outside it, then a
        // call that failed, neither of which anybody is to be led to.
        update(str_cstr(
            g_arena,
            str_fmt(g_arena,
                    "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t3\",\"title\":"
                    "\"Looking at sub/b.txt\",\"kind\":\"read\",\"status\":\"in_progress\","
                    "\"locations\":[{\"path\":\"%s/a.txt\"},{\"path\":\"%s/sub/b.txt\","
                    "\"line\":2},{\"line\":9}]}",
                    g_cwd, g_cwd)));
        update("{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":\"t3\",\"status\":"
               "\"completed\"}");
        update("{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t4\",\"title\":"
               "\"Looking outside\",\"kind\":\"read\",\"status\":\"completed\","
               "\"locations\":[{\"path\":\"/etc/hosts\",\"line\":1}]}");
        update(str_cstr(g_arena,
                        str_fmt(g_arena,
                                "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t6\",\"title\":"
                                "\"A call that fails\",\"kind\":\"read\",\"status\":\"failed\","
                                "\"locations\":[{\"path\":\"%s/a.txt\",\"line\":5}]}",
                                g_cwd)));
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"located\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("terminal")) != STR_NPOS) {
        // A command through the client's terminal: create, show, wait, read, release.
        request(200, "terminal/create",
                str_fmt(g_arena,
                        "{\"sessionId\":\"sess_1\",\"command\":\"sh\",\"args\":[\"-c\","
                        "\"echo \\\"it\x27s %s\\\" && echo inside > t.txt\"],\"env\":[{\"name\":"
                        "\"GREETING\",\"value\":\"hi\"}],\"cwd\":\"%s\"}",
                        str_find(text, S("env")) != STR_NPOS ? "$GREETING" : "a terminal", g_cwd));
        const JsonValue *made = wait_reply(200, &cancelled);
        Str term = json_str(json_path(made, "result.terminalId"), S(""));
        if (!term.len) {
            Str why = json_str(json_path(made, "error.message"), S("?"));
            update(
                str_cstr(g_arena, str_fmt(g_arena,
                                          "{\"sessionUpdate\":\"agent_message_chunk\",\"content\":"
                                          "{\"type\":\"text\",\"text\":\"no terminal: %.*s\"}}",
                                          STR_ARG(why))));
            respond(id, "{\"stopReason\":\"end_turn\"}");
            return;
        }
        update(
            str_cstr(g_arena, str_fmt(g_arena,
                                      "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t7\","
                                      "\"title\":\"Run a command\",\"kind\":\"execute\",\"status\":"
                                      "\"in_progress\",\"content\":[{\"type\":\"terminal\","
                                      "\"terminalId\":\"%.*s\"}]}",
                                      STR_ARG(term))));
        Str ask =
            str_fmt(g_arena, "{\"sessionId\":\"sess_1\",\"terminalId\":\"%.*s\"}", STR_ARG(term));
        request(201, "terminal/wait_for_exit", ask);
        i64 code = json_int(json_path(wait_reply(201, &cancelled), "result.exitCode"), -1);
        request(202, "terminal/output", ask);
        Str out = json_str(json_path(wait_reply(202, &cancelled), "result.output"), S(""));
        while (out.len && out.ptr[out.len - 1] == '\n') out.len--;
        request(203, "terminal/release", ask);
        wait_reply(203, &cancelled);
        update("{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":\"t7\",\"status\":"
               "\"completed\"}");
        ByteBuf said = {0};
        JsonWriter w = json_writer(&said);
        json_write_str(&w, str_fmt(g_arena, "exit %lld: %.*s", (long long)code, STR_ARG(out)));
        update(str_cstr(g_arena, str_fmt(g_arena,
                                         "{\"sessionUpdate\":\"agent_message_chunk\",\"content\":"
                                         "{\"type\":\"text\",\"text\":%.*s}}",
                                         (int)said.len, (const char *)said.items)));
        array_free(&said);
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("plan")) != STR_NPOS) {
        update("{\"sessionUpdate\":\"plan\",\"entries\":[{\"content\":\"Read a.txt\","
               "\"priority\":\"high\",\"status\":\"in_progress\"},{\"content\":\"Change it\","
               "\"priority\":\"medium\",\"status\":\"pending\"}]}");
        update("{\"sessionUpdate\":\"plan\",\"entries\":[{\"content\":\"Read a.txt\","
               "\"priority\":\"high\",\"status\":\"completed\"},{\"content\":\"Change it\","
               "\"priority\":\"medium\",\"status\":\"in_progress\"}]}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"planned\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("wait")) != STR_NPOS) {
        update("{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t9\",\"title\":\"A long job\","
               "\"kind\":\"other\",\"status\":\"in_progress\"}");
        wait_reply(-1, &cancelled);
        respond(id, "{\"stopReason\":\"cancelled\"}");
        return;
    }
    if (str_find(text, S("rich")) != STR_NPOS) {
        // What is not plain text: a diff and output under a call, a link and a picture.
        update("{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t5\",\"title\":\"Edit `a.txt`\","
               "\"kind\":\"edit\",\"status\":\"in_progress\",\"content\":[{\"type\":\"diff\","
               "\"path\":\"a.txt\",\"oldText\":\"a\\n\",\"newText\":\"b\\n\"}]}");
        update("{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":\"t5\",\"status\":"
               "\"completed\",\"content\":[{\"type\":\"content\",\"content\":{\"type\":"
               "\"text\",\"text\":\"Done.\"}}]}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"See\"}}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":"
               "\"resource_link\",\"uri\":\"file:///p/a.txt\",\"name\":\"a.txt\"}}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"image\","
               "\"mimeType\":\"image/gif\",\"data\":\"R0lGODlh\"}}");
        respond(id, "{\"stopReason\":\"end_turn\"}");
        return;
    }
    if (str_find(text, S("edit")) == STR_NPOS) {
        update("{\"sessionUpdate\":\"agent_thought_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"thinking\"}}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"Hello \"}}");
        update("{\"sessionUpdate\":\"plan\",\"entries\":[]}");
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"from the agent\"}}");
        update("{\"sessionUpdate\":\"usage_update\",\"used\":1200,\"size\":200000,"
               "\"cost\":{\"amount\":0.25,\"currency\":\"USD\"}}");
        respond(id, "{\"stopReason\":\"end_turn\",\"usage\":{\"inputTokens\":9,"
                    "\"outputTokens\":4,\"cachedReadTokens\":3,\"totalTokens\":16}}");
        return;
    }
    update("{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t1\",\"title\":\"Reading a.txt\","
           "\"kind\":\"read\",\"status\":\"pending\"}");
    request(100, "fs/read_text_file", file_params("a.txt", S(""), false));
    Str content = json_str(json_path(wait_reply(100, &cancelled), "result.content"), S(""));
    update(
        "{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":\"t1\",\"status\":\"completed\"}");
    request(101, "session/request_permission",
            S("{\"sessionId\":\"sess_1\",\"toolCall\":{\"toolCallId\":\"t2\",\"title\":"
              "\"Edit a.txt\"},\"options\":[{\"optionId\":\"allow-once\",\"name\":\"Allow once\","
              "\"kind\":\"allow_once\"},{\"optionId\":\"reject-once\",\"name\":\"Reject\","
              "\"kind\":\"reject_once\"}]}"));
    const JsonValue *answer = wait_reply(101, &cancelled);
    Str chosen = json_str(json_path(answer, "result.outcome.optionId"), S(""));
    if (!str_eq(chosen, S("allow-once"))) {
        update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
               "\"text\":\"not allowed\"}}");
        respond(id, cancelled ? "{\"stopReason\":\"cancelled\"}" : "{\"stopReason\":\"end_turn\"}");
        return;
    }
    // The first line gets a word more.
    usize nl = MIN(str_find_char(content, '\n'), content.len);
    Str changed = str_fmt(g_arena, "%.*s (by the external agent)%.*s", (int)nl, content.ptr,
                          (int)(content.len - nl), content.ptr + nl);
    request(102, "fs/write_text_file", file_params("a.txt", changed, true));
    bool wrote = json_get(wait_reply(102, &cancelled), "result") != NULL;
    request(103, "fs/write_text_file",
            file_params("/tmp/wye-outside-the-project.txt", S("x"), true));
    bool outside = json_get(wait_reply(103, &cancelled), "result") != NULL;
    request(104, "fs/read_text_file", file_params("ignored.txt", S(""), false));
    bool ignored = json_get(wait_reply(104, &cancelled), "result") != NULL;
    update(str_cstr(g_arena,
                    str_fmt(g_arena,
                            "{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":"
                            "\"text\",\"text\":\"wrote: %s, outside: %s, ignored: %s\"}}",
                            wrote ? "yes" : "no", outside ? "ALLOWED" : "refused",
                            ignored ? "READ" : "refused")));
    respond(id, "{\"stopReason\":\"end_turn\"}");
}

// Two models, the second in a group, as the protocol's configOptions.
static char g_model[32] = "default";
static char g_mode[32] = "ask";

// With --toggles: two on/off options more, one whose name Wye has an icon for.
static bool g_toggles, g_fast, g_verbose;

static const char *toggle_option(const char *id, const char *name, bool on) {
    return str_cstr(g_arena, str_fmt(g_arena,
                                     ",{\"id\":\"%s\",\"name\":\"%s\",\"type\":\"select\","
                                     "\"currentValue\":\"%s\",\"options\":[{\"value\":\"on\","
                                     "\"name\":\"On\"},{\"value\":\"off\",\"name\":\"Off\"}]}",
                                     id, name, on ? "on" : "off"));
}

static const char *config_options(void) {
    return str_cstr(
        g_arena,
        str_fmt(g_arena,
                "["
                "{\"id\":\"model\",\"name\":\"Model\",\"category\":\"model\",\"type\":\"select\","
                "\"currentValue\":\"%s\",\"options\":[{\"value\":\"default\",\"name\":\"Default\","
                "\"description\":\"The usual "
                "one\"},{\"group\":\"more\",\"name\":\"More\",\"options\":[{\"value\":\"fast\","
                "\"name\":\"Fast\"}]}]}"
                ",{\"id\":\"mode\",\"name\":\"Mode\",\"category\":\"mode\",\"type\":\"select\","
                "\"currentValue\":\"%s\",\"options\":[{\"value\":\"ask\",\"name\":\"Ask\"},"
                "{\"value\":\"auto\",\"name\":\"Auto\"}]}%s%s]",
                g_model, g_mode, g_toggles ? toggle_option("fast_mode", "Fast mode", g_fast) : "",
                g_toggles ? toggle_option("verbose", "Verbose", g_verbose) : ""));
}

// With --auth: whether somebody signed in, by a request or by the file being there.
static const char *g_auth_file;
static bool g_signed_in;

static bool signed_in(void) {
    FILE *f = g_auth_file ? fopen(g_auth_file, "r") : NULL;
    if (f) fclose(f);
    return !g_auth_file || g_signed_in || f;
}

int main(int argc, char **argv) {
    bool can_load = !(argc > 1 && !strcmp(argv[1], "--no-load"));
    // With --replay-call, a loaded session tells a tool call again, with where it was.
    bool replay_call = argc > 1 && !strcmp(argv[1], "--replay-call");
    g_toggles = argc > 1 && !strcmp(argv[1], "--toggles");
    // With --images-only, it takes images in a prompt but no audio and no embedded files.
    bool images_only = argc > 1 && !strcmp(argv[1], "--images-only");
    if (argc > 2 && !strcmp(argv[1], "--auth")) g_auth_file = argv[2];
    g_arena = arena_new(0);
    for (;;) {
        arena_clear(g_arena);
        const JsonValue *msg = next_message();
        const JsonValue *id = json_get(msg, "id"), *params = json_get(msg, "params");
        Str method = json_str(json_get(msg, "method"), S(""));
        if (str_eq(method, S("initialize"))) {
            if (json_int(json_get(params, "protocolVersion"), 0) != 1) exit(3);
            // The client says it can run a sign-in in a terminal.
            if (!json_bool(json_get(json_get(json_get(params, "clientCapabilities"), "_meta"),
                                    "terminal-auth"),
                           false))
                exit(7);
            if (g_auth_file) {
                respond(
                    id,
                    str_cstr(
                        g_arena,
                        str_fmt(
                            g_arena,
                            "{\"protocolVersion\":1,\"agentCapabilities\":{\"loadSession\":true,"
                            "\"promptCapabilities\":{\"image\":true}},\"authMethods\":["
                            "{\"id\":\"fake-login\",\"name\":\"Fake "
                            "Account\",\"description\":\"x\"},"
                            "{\"id\":\"fake-broken\",\"name\":\"Broken Account\"},"
                            "{\"id\":\"fake-terminal\",\"name\":\"Fake Terminal\",\"_meta\":"
                            "{\"terminal-auth\":{\"command\":\"/usr/bin/touch\",\"args\":[\"%s\"],"
                            "\"label\":\"Fake Login\"}}},"
                            "{\"id\":\"bad\\u0007id\",\"name\":\"Never Shown\"},"
                            "{\"id\":\"fake-odd\",\"name\":\"Odd "
                            "Words\",\"_meta\":{\"terminal-auth\":"
                            "{\"command\":\"echo\",\"args\":[\"it's\",\"a b\",\"$HOME\"]}}}]}",
                            g_auth_file)));
                continue;
            }
            if (images_only) {
                respond(id, "{\"protocolVersion\":1,\"agentCapabilities\":{\"promptCapabilities\":"
                            "{\"image\":true}},\"authMethods\":[]}");
                continue;
            }
            respond(id,
                    can_load
                        ? "{\"protocolVersion\":1,\"agentCapabilities\":{\"loadSession\":"
                          "true,\"promptCapabilities\":{\"image\":true,\"audio\":true,"
                          "\"embeddedContext\":true}},\"authMethods\":[]}"
                        : "{\"protocolVersion\":1,\"agentCapabilities\":{\"promptCapabilities\":"
                          "{\"image\":true,\"audio\":true,\"embeddedContext\":true}},"
                          "\"authMethods\":[]}");
        } else if (str_eq(method, S("authenticate"))) {
            if (str_eq(json_str(json_get(params, "methodId"), S("")), S("fake-login"))) {
                g_signed_in = true;
                respond(id, "{}");
            } else {
                respond_error(id, "that account is closed");
            }
        } else if (!signed_in() &&
                   (str_eq(method, S("session/load")) || str_eq(method, S("session/new")))) {
            respond_code(id, -32000, "Authentication required");
        } else if (str_eq(method, S("session/load"))) {
            Str cwd = json_str(json_get(params, "cwd"), S(""));
            if (!can_load) exit(6);
            if (!str_eq(json_str(json_get(params, "sessionId"), S("")), S("sess_1")) || !cwd.len ||
                cwd.len >= sizeof g_cwd) {
                respond_error(id, "no such session");
                continue;
            }
            memcpy(g_cwd, cwd.ptr, cwd.len);
            g_cwd[cwd.len] = 0;
            update("{\"sessionUpdate\":\"user_message_chunk\",\"content\":{\"type\":\"text\","
                   "\"text\":\"hello\"}}");
            update("{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\","
                   "\"text\":\"Hello from the agent\"}}");
            if (replay_call)
                update(str_cstr(
                    g_arena,
                    str_fmt(g_arena,
                            "{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t8\",\"title\":"
                            "\"Read before\",\"kind\":\"read\",\"status\":\"completed\","
                            "\"locations\":[{\"path\":\"%s/a.txt\",\"line\":7}]}",
                            g_cwd)));
            respond(id, str_cstr(g_arena,
                                 str_fmt(g_arena, "{\"configOptions\":%s}", config_options())));
        } else if (str_eq(method, S("session/new"))) {
            Str cwd = json_str(json_get(params, "cwd"), S(""));
            const JsonValue *servers = json_get(params, "mcpServers");
            if (!cwd.len || cwd.len >= sizeof g_cwd || !servers || servers->type != JSON_ARRAY)
                exit(4);
            memcpy(g_cwd, cwd.ptr, cwd.len);
            g_cwd[cwd.len] = 0;
            g_servers[0] = 0;
            for (u32 k = 0; k < servers->item_count; k++) {
                const JsonValue *server = servers->items[k], *args = json_get(server, "args");
                usize at = strlen(g_servers);
                snprintf(g_servers + at, sizeof g_servers - at, "%s%.*s: %.*s", k ? "; " : "",
                         STR_ARG(json_str(json_get(server, "name"), S("?"))),
                         STR_ARG(json_str(json_get(server, "command"), S("?"))));
                for (u32 n = 0; args && args->type == JSON_ARRAY && n < args->item_count; n++) {
                    at = strlen(g_servers);
                    snprintf(g_servers + at, sizeof g_servers - at, " %.*s",
                             STR_ARG(json_str(args->items[n], S("?"))));
                }
            }
            respond(id, str_cstr(g_arena,
                                 str_fmt(g_arena, "{\"sessionId\":\"sess_1\",\"configOptions\":%s}",
                                         config_options())));
        } else if (str_eq(method, S("session/set_config_option"))) {
            Str value = json_str(json_get(params, "value"), S(""));
            Str config = json_str(json_get(params, "configId"), S(""));
            bool fast = str_eq(config, S("fast_mode"));
            if (g_toggles && (fast || str_eq(config, S("verbose"))) &&
                (str_eq(value, S("on")) || str_eq(value, S("off")))) {
                *(fast ? &g_fast : &g_verbose) = str_eq(value, S("on"));
                respond(id, str_cstr(g_arena,
                                     str_fmt(g_arena, "{\"configOptions\":%s}", config_options())));
                continue;
            }
            if (str_eq(json_str(json_get(params, "configId"), S("")), S("mode")) &&
                (str_eq(value, S("ask")) || str_eq(value, S("auto")))) {
                memcpy(g_mode, value.ptr, value.len);
                g_mode[value.len] = 0;
                respond(id, str_cstr(g_arena,
                                     str_fmt(g_arena, "{\"configOptions\":%s}", config_options())));
                continue;
            }
            if (!str_eq(json_str(json_get(params, "configId"), S("")), S("model")) ||
                !(str_eq(value, S("default")) || str_eq(value, S("fast")))) {
                respond_error(id, "no such model");
                continue;
            }
            memcpy(g_model, value.ptr, value.len);
            g_model[value.len] = 0;
            respond(id, str_cstr(g_arena,
                                 str_fmt(g_arena, "{\"configOptions\":%s}", config_options())));
        } else if (str_eq(method, S("session/prompt"))) {
            if (!str_eq(json_str(json_get(params, "sessionId"), S("")), S("sess_1"))) exit(5);
            // Files come first (images, audio, resources): say what came, and the text after.
            const JsonValue *blocks = json_get(params, "prompt"), *first = json_at(blocks, 0);
            if (!str_eq(json_str(json_get(first, "type"), S("")), S("text"))) {
                Str list = S(""), text = S("");
                for (u32 k = 0; blocks && k < blocks->item_count; k++) {
                    const JsonValue *f = blocks->items[k];
                    Str type = json_str(json_get(f, "type"), S(""));
                    const JsonValue *res = json_get(f, "resource");
                    if (str_eq(type, S("text"))) {
                        text = json_str(json_get(f, "text"), S(""));
                    } else if (str_eq(type, S("resource"))) {
                        list = str_fmt(g_arena, "%.*s%sa resource %.*s at %.*s of %u base64 bytes",
                                       STR_ARG(list), list.len ? ", " : "",
                                       STR_ARG(json_str(json_get(res, "mimeType"), S(""))),
                                       STR_ARG(json_str(json_get(res, "uri"), S(""))),
                                       (u32)json_str(json_get(res, "blob"), S("")).len);
                    } else {
                        list = str_fmt(g_arena, "%.*s%s%s %.*s of %u base64 bytes", STR_ARG(list),
                                       list.len ? ", " : "",
                                       str_eq(type, S("image")) ? "an" : "audio,",
                                       STR_ARG(json_str(json_get(f, "mimeType"), S(""))),
                                       (u32)json_str(json_get(f, "data"), S("")).len);
                    }
                }
                ByteBuf said = {0};
                JsonWriter jw = json_writer(&said);
                json_begin_object(&jw);
                json_key(&jw, "sessionUpdate");
                json_write_str(&jw, S("agent_message_chunk"));
                json_key(&jw, "content");
                json_begin_object(&jw);
                json_key(&jw, "type");
                json_write_str(&jw, S("text"));
                json_key(&jw, "text");
                json_write_str(&jw,
                               str_fmt(g_arena, "%.*s, then: %.*s", STR_ARG(list), STR_ARG(text)));
                json_end_object(&jw);
                json_end_object(&jw);
                array_push(&said, 0);
                update((const char *)said.items);
                array_free(&said);
                respond(id, "{\"stopReason\":\"end_turn\"}");
                continue;
            }
            if (str_eq(json_str(json_get(first, "text"), S("")), S("expire"))) {
                g_signed_in = false;
                if (g_auth_file) remove(g_auth_file);
                respond_code(id, -32000, "Authentication required");
                continue;
            }
            if (str_eq(json_str(json_get(first, "text"), S("")), S("expire as codex"))) {
                g_signed_in = false;
                if (g_auth_file) remove(g_auth_file);
                respond_internal(id, "Your access token could not be refreshed.", "unauthorized");
                continue;
            }
            if (str_eq(json_str(json_get(first, "text"), S("")), S("fail"))) {
                respond_internal(id, "The model is overloaded.", NULL);
                continue;
            }
            if (!signed_in()) { // nobody has signed in again since
                respond_code(id, -32000, "Authentication required");
                continue;
            }
            prompt(id, json_str(json_get(first, "text"), S("")));
        }
    }
}
