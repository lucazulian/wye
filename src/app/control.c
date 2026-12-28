// The control socket (net/control.h): requests from scripts and agents, answered from the
// window's own state, and the client that sends them, `wye ctl`.
//
// The socket is the user's alone (mode 0600 in a private folder), so a request may do what the
// person could do at the keyboard: run actions, open files, start, steer and answer agent
// threads. It is not offered to the commands agents run: the sandbox keeps them off sockets
// (platform/command.h).
#include "app/app.h"

#include "ai/thread_file.h"
#include "ai/tools.h"
#include "ai/web.h"
#include "base/utf8.h"
#include "net/control.h"
#include "platform/os.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern const char k_wye_skill[];

#define WAITS_MAX 64

// A thread.wait not answered yet.
typedef struct Wait {
    u32 client;
    char request[220]; // its id, as JSON
    char thread[40];
    int until;       // a ThreadState, or -1: until it no longer works
    u64 deadline_ns; // 0: none
} Wait;

#define CALLS_MAX 16

// A browser.call not answered yet: a tool of the browser run for a thread, as its agent
// would run it.
typedef struct Call {
    u32 client;
    char request[220]; // its id, as JSON
    char thread[40];
    const ToolEnv *env; // the thread's, as it was when the call began
    ToolRun *run;
    u64 serial;
} Call;

struct ControlState {
    ControlServer *server;
    char path[1100]; // the socket's, while it is listened at
    Array(Wait) waits;
    Array(Call) calls;
    u64 call_serial;
    u64 asking;        // the call whose question the person has in front of them; 0: none
    WebQuestion asked; // that question
};

static struct ControlState *control_of(App *app) {
    if (!app->control) {
        app->control = calloc(1, sizeof *app->control);
        ASSERT(app->control);
    }
    return app->control;
}

static void wake(void *user) {
    platform_wake();
}

void control_init(App *app) {
    struct ControlState *cs = control_of(app);
    if (app->no_project || !app->settings.control_socket) return;
    ArenaMark scratch = scratch_begin(NULL);
    char real[PATH_MAX];
    const char *root = realpath(app->root, real) ? real : app->root;
    char *path =
        str_cstr(scratch.arena, control_socket_path(scratch.arena, str_from_cstr(root), true));
    Str why = S("its folder is not a private folder of yours");
    if (path[0]) cs->server = control_listen(path, wake, app, &why, scratch.arena);
    if (!cs->server) app_set_status(app, "no control socket: %.*s", STR_ARG(why));
    snprintf(cs->path, sizeof cs->path, "%s", cs->server ? path : "");
    scratch_end(scratch);
}

const char *control_socket(App *app) {
    struct ControlState *cs = control_of(app);
    return cs->server && cs->path[0] ? cs->path : NULL;
}

void control_shutdown(App *app) {
    struct ControlState *cs = control_of(app);
    UNUSED(app);
    control_close(cs->server);
    cs->server = NULL;
    array_free(&cs->waits);
    for (usize i = 0; i < cs->calls.len; i++) tool_free(cs->calls.items[i].run);
    array_free(&cs->calls);
    cs->asking = 0;
}

// --- answers ---------------------------------------------------------------------------------

typedef struct Out {
    ByteBuf buf;
    JsonWriter w;
} Out;

static void out_begin(Out *o) {
    o->buf = (ByteBuf){0};
    o->w = json_writer(&o->buf);
    json_begin_object(&o->w);
}

static void out_str(Out *o, const char *key, Str value) {
    json_key(&o->w, key);
    value.len = utf8_valid_prefix(value);
    json_write_str(&o->w, value);
}

static void out_reply(App *app, Out *o, const ControlRequest *r) {
    struct ControlState *cs = control_of(app);
    json_end_object(&o->w);
    control_reply(cs->server, r->client, r->id, (Str){(const char *)o->buf.items, o->buf.len});
    array_free(&o->buf);
}

static void ok(App *app, const ControlRequest *r) {
    struct ControlState *cs = control_of(app);
    control_reply(cs->server, r->client, r->id, S("{}"));
}

static void fail(App *app, const ControlRequest *r, int code, Str why) {
    struct ControlState *cs = control_of(app);
    control_fail(cs->server, r->client, r->id, code, why);
}

static Str param(const ControlRequest *r, const char *key) {
    return json_str(json_get(r->params, key), S(""));
}

static void reply_state(App *app, const ControlRequest *r, int state, bool timed_out) {
    Out o;
    out_begin(&o);
    out_str(&o, "state", str_from_cstr(thread_state_name((ThreadState)state)));
    if (timed_out) {
        json_key(&o.w, "timed_out");
        json_write_bool(&o.w, true);
    }
    out_reply(app, &o, r);
}

// --- the browser, for a script or an external agent ------------------------------------------

// browser.call: one of the browser's tools, on the thread's browser, in the thread's mode and
// under its site rules. It is answered when the call is: after the person's answer if it asks.
static void browser_call(App *app, const ControlRequest *r, Arena *arena) {
    struct ControlState *cs = control_of(app);
    Str id = param(r, "id"), tool = param(r, "tool");
    const JsonValue *input = json_get(r->params, "input");
    const ToolEnv *env = id.len < 40 ? agent_thread_env(app, id) : NULL;
    if (!tool_is_browser(tool)) {
        fail(app, r, CONTROL_INVALID_PARAMS, S("tool has to be one of the browser's tools"));
    } else if (!env) {
        fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
    } else if (cs->calls.len >= CALLS_MAX || r->id.len >= sizeof((Call *)0)->request) {
        fail(app, r, CONTROL_FAILED, S("too many calls at once"));
    } else {
        Call c = {.client = r->client, .env = env, .serial = ++cs->call_serial};
        memcpy(c.request, r->id.ptr, r->id.len);
        snprintf(c.thread, sizeof c.thread, "%.*s", STR_ARG(id));
        c.run = tool_start(env, tool, input ? input : json_parse(arena, S("{}"), NULL));
        array_push(&cs->calls, c);
        app->dirty = true;
    }
}

static Call *call_asking(struct ControlState *cs) {
    for (usize i = 0; cs->asking && i < cs->calls.len; i++)
        if (cs->calls.items[i].serial == cs->asking) return &cs->calls.items[i];
    return NULL;
}

static void call_answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct ControlState *cs = control_of(app);
    Call *c = call_asking(cs);
    cs->asking = 0;
    if (!c) return;
    bool yes = cs->asked.kind == WEB_ASK_SITE
                   ? agent_web_site_chosen(app, str_from_cstr(cs->asked.site), item->ref)
                   : item->ref >= 1;
    tool_answer(c->run, yes);
}

// The question of a call, asked as a thread's own is: "Refuse" first.
static void call_ask(App *app, Call *c, const WebQuestion *q) {
    struct ControlState *cs = control_of(app);
    char title[300];
    web_question_title(q, title, sizeof title);
    cs->asking = c->serial;
    cs->asked = *q;
    if (q->kind == WEB_ASK_SITE) {
        const char *choices[4];
        u32 count = agent_web_site_choices(app, choices);
        app_ask(app, title, choices, count, call_answered);
        return;
    }
    const char *choices[] = {"Refuse", q->kind == WEB_ASK_EVALUATE ? "Run"
                                       : q->kind == WEB_ASK_UPLOAD ? "Give the File"
                                                                   : "Save"};
    app_ask(app, title, choices, 2, call_answered);
}

static void calls_tick(App *app) {
    struct ControlState *cs = control_of(app);
    Call *asking = call_asking(cs);
    if (cs->asking && (!asking || !app->win->picker.open)) {
        // Closed without an answer, or the call went: a no.
        if (asking) tool_answer(asking->run, false);
        cs->asking = 0;
    }
    for (usize i = cs->calls.len; i-- > 0;) {
        Call *c = &cs->calls.items[i];
        ControlRequest r = {.client = c->client, .id = str_from_cstr(c->request)};
        Str text;
        bool failed, done = true;
        WebQuestion q;
        if (agent_thread_env(app, str_from_cstr(c->thread)) != c->env) {
            // Its environment went with the thread: nothing of the call is looked at again.
            if (control_client_alive(cs->server, c->client))
                fail(app, &r, CONTROL_FAILED, S("the thread was closed"));
        } else if (!control_client_alive(cs->server, c->client)) {
            ; // gone: nobody to tell, and the call is given up
        } else if (tool_poll(c->run, &text, &failed)) {
            Out o;
            out_begin(&o);
            out_str(&o, "text", text);
            json_key(&o.w, "failed");
            json_write_bool(&o.w, failed);
            if (tool_picture_path(c->run)[0])
                out_str(&o, "file", str_from_cstr(tool_picture_path(c->run)));
            out_reply(app, &o, &r);
        } else {
            done = false;
            if (!cs->asking && !app->win->picker.open && tool_asking(c->run, &q))
                call_ask(app, c, &q);
        }
        if (!done) continue;
        if (cs->asking == c->serial) cs->asking = 0;
        tool_free(c->run);
        array_remove(&cs->calls, i);
        app->dirty = true;
    }
}

// --- requests --------------------------------------------------------------------------------

static void open_file(App *app, const ControlRequest *r, Arena *arena) {
    Str path = param(r, "path");
    if (!path.len || memchr(path.ptr, 0, path.len)) {
        fail(app, r, CONTROL_INVALID_PARAMS, S("path has to be a file's path"));
        return;
    }
    char *abs = path.ptr[0] == '/'
                    ? str_cstr(arena, path)
                    : str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(path)));
    if (!os_file_info(abs).exists) {
        fail(app, r, CONTROL_FAILED, str_fmt(arena, "%s is not there", abs));
        return;
    }
    Tab *t = app_open_path(app, abs);
    i64 line = json_int(json_get(r->params, "line"), 0);
    if (t && t->ed && line > 1) {
        const Rope *rope = buf_text(t->od->doc->buf);
        u32 row = (u32)MIN((u64)line - 1, (u64)rope_line_count(rope) - 1);
        editor_set_cursor(t->ed, rope_line_start(rope, row));
    }
    app->dirty = true;
    if (t)
        ok(app, r);
    else
        fail(app, r, CONTROL_FAILED, S("the file cannot be opened"));
}

static void handle(App *app, const ControlRequest *r, Arena *arena) {
    struct ControlState *cs = control_of(app);
    Str m = r->method, id = param(r, "id"), why = S("");
#define IS(name) str_eq(m, S(name))
    if (IS("ping")) {
        Out o;
        out_begin(&o);
        out_str(&o, "root", str_from_cstr(app->root));
        json_key(&o.w, "pid");
        json_write_int(&o.w, (i64)getpid());
        out_reply(app, &o, r);
    } else if (IS("actions")) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_begin_array(&w);
        for (u32 i = 0; i < app_action_count(); i++)
            json_write_str(&w, str_from_cstr(app_action_name(i)));
        json_end_array(&w);
        control_reply(cs->server, r->client, r->id, (Str){(const char *)b.items, b.len});
        array_free(&b);
    } else if (IS("action.run")) {
        Str name = param(r, "name");
        if (!name.len || name.len > 1000 || memchr(name.ptr, 0, name.len))
            fail(app, r, CONTROL_INVALID_PARAMS, S("name has to be an action's name"));
        else if (!app_run_action(app, str_cstr(arena, name)))
            fail(app, r, CONTROL_FAILED, str_fmt(arena, "no action is called %.*s", STR_ARG(name)));
        else
            ok(app, r);
        app->dirty = true;
    } else if (IS("query")) {
        Str value, error = S("");
        if (!app_query(app, param(r, "query"), arena, &value, &error)) {
            fail(app, r, CONTROL_FAILED, error);
        } else {
            Out o;
            out_begin(&o);
            out_str(&o, "value", value);
            out_reply(app, &o, r);
        }
    } else if (IS("file.open")) {
        open_file(app, r, arena);
    } else if (IS("thread.list")) {
        control_reply(cs->server, r->client, r->id, agent_threads_json(app, arena));
    } else if (IS("thread.new")) {
        char made[40];
        if (!agent_thread_new(app, param(r, "agent"), param(r, "worktree"), param(r, "prompt"),
                              made, arena, &why)) {
            fail(app, r, CONTROL_FAILED, why);
        } else {
            Out o;
            out_begin(&o);
            out_str(&o, "id", str_from_cstr(made));
            out_reply(app, &o, r);
        }
    } else if (IS("thread.send")) {
        if (agent_thread_send(app, id, param(r, "text"), arena, &why))
            ok(app, r);
        else
            fail(app, r, CONTROL_FAILED, why);
    } else if (IS("thread.state")) {
        int state = agent_thread_state(app, id);
        if (state < 0)
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
        else
            reply_state(app, r, state, false);
    } else if (IS("thread.wait")) {
        int until = -1;
        Str name = param(r, "until");
        ThreadState st;
        if (name.len && !thread_state_parse(name, &st)) {
            fail(app, r, CONTROL_INVALID_PARAMS,
                 S("until is idle, working, done, failed or asking"));
        } else if (agent_thread_state(app, id) < 0) {
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
        } else if (cs->waits.len >= WAITS_MAX || r->id.len >= sizeof((Wait *)0)->request) {
            fail(app, r, CONTROL_FAILED, S("too many waits at once"));
        } else {
            if (name.len) until = (int)st;
            i64 ms = json_int(json_get(r->params, "timeout_ms"), 0);
            Wait w = {.client = r->client,
                      .until = until,
                      .deadline_ns =
                          ms > 0 ? os_now_ns() + (u64)MIN(ms, 86400000) * 1000000ull : 0};
            memcpy(w.request, r->id.ptr, r->id.len);
            snprintf(w.thread, sizeof w.thread, "%.*s", (int)MIN(id.len, 39), id.ptr);
            array_push(&cs->waits, w);
        }
    } else if (IS("thread.read")) {
        Str text;
        if (!agent_thread_text(app, id, json_bool(json_get(r->params, "transcript"), false), arena,
                               &text)) {
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
        } else {
            Out o;
            out_begin(&o);
            out_str(&o, "text", text);
            out_reply(app, &o, r);
        }
    } else if (IS("thread.diff")) {
        Str diff;
        if (!agent_thread_diff(app, id, arena, &diff)) {
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
        } else {
            Out o;
            out_begin(&o);
            out_str(&o, "diff", diff);
            out_reply(app, &o, r);
        }
    } else if (IS("thread.stop")) {
        if (agent_thread_stop(app, id))
            ok(app, r);
        else
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
    } else if (IS("thread.answer")) {
        const JsonValue *allow = json_get(r->params, "allow");
        if (!allow || allow->type != JSON_BOOL)
            fail(app, r, CONTROL_INVALID_PARAMS, S("allow has to be true or false"));
        else if (agent_thread_answer(app, id, allow->boolean, arena, &why))
            ok(app, r);
        else
            fail(app, r, CONTROL_FAILED, why);
    } else if (IS("browser.call")) {
        browser_call(app, r, arena);
    } else if (IS("browser.record") || IS("browser.close")) {
        char said[240] = "", thread[40];
        const JsonValue *on = json_get(r->params, "on");
        snprintf(thread, sizeof thread, "%.*s", (int)MIN(id.len, 39), id.ptr);
        if (agent_thread_state(app, id) < 0)
            fail(app, r, CONTROL_FAILED, S("no open thread has that id"));
        else if (IS("browser.record") && (!on || on->type != JSON_BOOL))
            fail(app, r, CONTROL_INVALID_PARAMS, S("on has to be true or false"));
        else if (IS("browser.record")
                     ? agent_browser_record_of(app, thread, on->boolean, said, sizeof said)
                     : agent_browser_close_thread(app, thread, said, sizeof said))
            ok(app, r);
        else
            fail(app, r, CONTROL_FAILED, str_from_cstr(said));
    } else if (IS("thread.mode")) {
        if (agent_thread_set_mode(app, id, param(r, "mode"), arena, &why))
            ok(app, r);
        else
            fail(app, r, CONTROL_FAILED, why);
    } else {
        fail(app, r, CONTROL_NO_METHOD, str_fmt(arena, "no method is called %.*s", STR_ARG(m)));
    }
#undef IS
}

void control_tick(App *app) {
    struct ControlState *cs = control_of(app);
    if (!cs->server) return;
    ArenaMark scratch = scratch_begin(NULL);
    ControlRequest *reqs;
    u32 n = control_poll(cs->server, scratch.arena, &reqs);
    for (u32 i = 0; i < n; i++) handle(app, &reqs[i], scratch.arena);
    // Waits whose thread got there, or whose time ran out.
    u64 now = os_now_ns();
    for (usize i = cs->waits.len; i-- > 0;) {
        Wait *w = &cs->waits.items[i];
        ControlRequest r = {.client = w->client, .id = str_from_cstr(w->request)};
        int state = agent_thread_state(app, str_from_cstr(w->thread));
        bool done = true;
        if (!control_client_alive(cs->server, w->client))
            ; // gone: nobody to tell
        else if (state < 0)
            fail(app, &r, CONTROL_FAILED, S("the thread was closed"));
        else if (w->until < 0 ? state != THREAD_WORKING : state == w->until)
            reply_state(app, &r, state, false);
        else if (w->deadline_ns && now >= w->deadline_ns)
            reply_state(app, &r, state, true);
        else
            done = false;
        if (done) array_remove(&cs->waits, i);
    }
    usize calls = cs->calls.len;
    calls_tick(app);
    // What was answered goes out now rather than at the next request.
    if (n || cs->waits.len || calls) control_poll(cs->server, scratch.arena, &reqs);
    scratch_end(scratch);
}

u32 control_wait_ms(App *app, u32 ms) {
    struct ControlState *cs = control_of(app);
    UNUSED(app);
    u64 now = os_now_ns();
    for (usize i = 0; i < cs->waits.len; i++) {
        u64 d = cs->waits.items[i].deadline_ns;
        if (d) ms = (u32)MIN((u64)ms, d > now ? (d - now) / 1000000 + 1 : 0);
    }
    return ms;
}

// --- wye ctl -----------------------------------------------------------------------------------

static int usage(void) {
    fprintf(stderr,
            "usage: wye ctl [--socket PATH | --project DIR] [--json] COMMAND...\n"
            "  threads | new [--worktree NAME] [--agent NAME] [PROMPT...] | send ID TEXT...\n"
            "  wait ID [--until STATE] [--timeout SECONDS] | read ID [--transcript] | diff ID\n"
            "  answer ID yes|no | mode ID ask|auto|plan | stop ID\n"
            "  action NAME | actions | query QUERY... | open PATH[:LINE] | ping\n"
            "  browser ID open URL | snapshot | click REF | type REF TEXT... | screenshot PATH\n"
            "             | record on|off | close\n"
            "  mcp ID   (an MCP server on standard input and output: the browser's tools)\n"
            "  call METHOD [JSON] | --skill\n");
    return 2;
}

static Str joined(Arena *arena, int argc, char **argv) {
    Str out = S("");
    for (int i = 0; i < argc; i++)
        out = str_fmt(arena, "%.*s%s%s", STR_ARG(out), i ? " " : "", argv[i]);
    return out;
}

static Str json_string(Arena *arena, Str s) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, s);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// The socket of the window whose project holds `dir` (or a folder above it).
static char *find_socket(Arena *arena, const char *dir) {
    char real[PATH_MAX];
    if (!realpath(dir, real)) return NULL;
    Str at = str_from_cstr(real);
    for (;;) {
        char *path = str_cstr(arena, control_socket_path(arena, at, false));
        if (!path[0]) return NULL; // the folder is not this user's own
        if (os_file_info(path).exists) return path;
        usize slash = at.len;
        while (slash > 0 && at.ptr[slash - 1] != '/') slash--;
        if (slash <= 1) return NULL;
        at = str_sub(at, 0, slash - 1);
    }
}

int control_main(int argc, char **argv) {
    Arena *arena = arena_new(0);
    const char *socket = getenv("WYE_SOCKET"), *project = NULL;
    bool json = false;
    int i = 0;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "--socket") && i + 1 < argc) {
            socket = argv[++i];
        } else if (!strcmp(argv[i], "--project") && i + 1 < argc) {
            project = argv[++i];
            socket = NULL;
        } else if (!strcmp(argv[i], "--json")) {
            json = true;
        } else if (!strcmp(argv[i], "--skill")) {
            fputs(k_wye_skill, stdout);
            return 0;
        } else {
            return usage();
        }
    }
    if (i >= argc) return usage();
    const char *cmd = argv[i++];
    char **args = argv + i;
    int nargs = argc - i;
    if (!socket || !*socket) {
        char cwd[PATH_MAX];
        const char *from = project ? project : getcwd(cwd, sizeof cwd);
        socket = from ? find_socket(arena, from) : NULL;
        if (!socket) {
            fprintf(stderr, "wye ctl: no Wye window has %s or a folder above it open\n",
                    from ? from : "this folder");
            return 3;
        }
    }
    // The request, from the command and its words.
    Str method = S(""), params = S("{}");
    const char *id = nargs > 0 ? args[0] : "";
    Str id_json = json_string(arena, str_from_cstr(id));
    u32 timeout_ms = 30000;
    bool wait_cmd = false;
    const char *save_to = NULL; // where a screenshot is to be copied
    if (!strcmp(cmd, "mcp") && nargs == 1) {
        int status = control_mcp_main(socket, id);
        arena_free(arena);
        return status;
    }
#define IS(name) !strcmp(cmd, name)
    if (IS("ping") || IS("actions")) {
        method = str_from_cstr(cmd);
    } else if (IS("threads")) {
        method = S("thread.list");
    } else if (IS("new")) {
        Str worktree = S(""), agent = S("");
        int k = 0;
        for (; k + 1 < nargs && args[k][0] == '-'; k += 2) {
            if (!strcmp(args[k], "--worktree"))
                worktree = str_from_cstr(args[k + 1]);
            else if (!strcmp(args[k], "--agent"))
                agent = str_from_cstr(args[k + 1]);
            else
                return usage();
        }
        method = S("thread.new");
        params = str_fmt(arena, "{\"worktree\":%.*s,\"agent\":%.*s,\"prompt\":%.*s}",
                         STR_ARG(json_string(arena, worktree)), STR_ARG(json_string(arena, agent)),
                         STR_ARG(json_string(arena, joined(arena, nargs - k, args + k))));
    } else if (IS("send") && nargs >= 2) {
        method = S("thread.send");
        params = str_fmt(arena, "{\"id\":%.*s,\"text\":%.*s}", STR_ARG(id_json),
                         STR_ARG(json_string(arena, joined(arena, nargs - 1, args + 1))));
    } else if (IS("wait") && nargs >= 1) {
        Str until = S("");
        u32 seconds = 0;
        for (int k = 1; k + 1 < nargs; k += 2) {
            if (!strcmp(args[k], "--until"))
                until = str_from_cstr(args[k + 1]);
            else if (strcmp(args[k], "--timeout") != 0 ||
                     !str_to_u32(str_from_cstr(args[k + 1]), &seconds))
                return usage();
        }
        method = S("thread.wait");
        params =
            str_fmt(arena, "{\"id\":%.*s,\"until\":%.*s,\"timeout_ms\":%llu}", STR_ARG(id_json),
                    STR_ARG(json_string(arena, until)), (unsigned long long)seconds * 1000);
        timeout_ms = seconds ? seconds * 1000 + 5000 : 0;
        wait_cmd = true;
    } else if (IS("read") && nargs >= 1) {
        bool whole = nargs > 1 && !strcmp(args[1], "--transcript");
        method = S("thread.read");
        params = str_fmt(arena, "{\"id\":%.*s,\"transcript\":%s}", STR_ARG(id_json),
                         whole ? "true" : "false");
    } else if ((IS("diff") || IS("stop") || IS("state")) && nargs == 1) {
        method = str_fmt(arena, "thread.%s", cmd);
        params = str_fmt(arena, "{\"id\":%.*s}", STR_ARG(id_json));
    } else if (IS("answer") && nargs == 2 && (!strcmp(args[1], "yes") || !strcmp(args[1], "no"))) {
        method = S("thread.answer");
        params = str_fmt(arena, "{\"id\":%.*s,\"allow\":%s}", STR_ARG(id_json),
                         !strcmp(args[1], "yes") ? "true" : "false");
    } else if (IS("mode") && nargs == 2) {
        method = S("thread.mode");
        params = str_fmt(arena, "{\"id\":%.*s,\"mode\":%.*s}", STR_ARG(id_json),
                         STR_ARG(json_string(arena, str_from_cstr(args[1]))));
    } else if (IS("action") && nargs == 1) {
        method = S("action.run");
        params = str_fmt(arena, "{\"name\":%.*s}", STR_ARG(id_json));
    } else if (IS("query") && nargs >= 1) {
        method = S("query");
        params = str_fmt(arena, "{\"query\":%.*s}",
                         STR_ARG(json_string(arena, joined(arena, nargs, args))));
    } else if (IS("open") && nargs == 1) {
        u32 line, col;
        Str path = project_split_location(str_from_cstr(args[0]), &line, &col);
        char cwd[PATH_MAX], *abs = NULL;
        if (path.ptr[0] != '/' && getcwd(cwd, sizeof cwd))
            abs = str_cstr(arena, str_fmt(arena, "%s/%.*s", cwd, STR_ARG(path)));
        method = S("file.open");
        params = str_fmt(arena, "{\"path\":%.*s,\"line\":%u}",
                         STR_ARG(json_string(arena, abs ? str_from_cstr(abs) : path)), line);
    } else if (IS("browser") && nargs >= 2) {
        const char *what = args[1];
        Str tool = S(""), input = S("{}");
        Str first = json_string(arena, str_from_cstr(nargs > 2 ? args[2] : ""));
        timeout_ms = 0; // a call may wait for the person's answer
        if (!strcmp(what, "open") && nargs == 3) {
            tool = S("browser_open");
            input = str_fmt(arena, "{\"url\":%.*s}", STR_ARG(first));
        } else if (!strcmp(what, "snapshot") && nargs == 2) {
            tool = S("browser_snapshot");
        } else if (!strcmp(what, "click") && nargs == 3) {
            tool = S("browser_click");
            input = str_fmt(arena, "{\"ref\":%.*s}", STR_ARG(first));
        } else if (!strcmp(what, "type") && nargs >= 4) {
            tool = S("browser_type");
            input = str_fmt(arena, "{\"ref\":%.*s,\"text\":%.*s}", STR_ARG(first),
                            STR_ARG(json_string(arena, joined(arena, nargs - 3, args + 3))));
        } else if (!strcmp(what, "screenshot") && nargs == 3) {
            tool = S("browser_screenshot");
            save_to = args[2];
        } else if (!strcmp(what, "record") && nargs == 3 &&
                   (!strcmp(args[2], "on") || !strcmp(args[2], "off"))) {
            method = S("browser.record");
            params = str_fmt(arena, "{\"id\":%.*s,\"on\":%s}", STR_ARG(id_json),
                             !strcmp(args[2], "on") ? "true" : "false");
        } else if (!strcmp(what, "close") && nargs == 2) {
            method = S("browser.close");
            params = str_fmt(arena, "{\"id\":%.*s}", STR_ARG(id_json));
        } else {
            return usage();
        }
        if (tool.len) {
            method = S("browser.call");
            params = str_fmt(arena, "{\"id\":%.*s,\"tool\":\"%.*s\",\"input\":%.*s}",
                             STR_ARG(id_json), STR_ARG(tool), STR_ARG(input));
        }
    } else if (IS("call") && nargs >= 1) {
        method = str_from_cstr(args[0]);
        params = nargs > 1 ? str_from_cstr(args[1]) : S("{}");
        json = true;
    } else {
        return usage();
    }
#undef IS
    Str result, error;
    int code;
    bool done = control_call(socket, method, params, timeout_ms, arena, &result, &error, &code);
    if (!done) {
        fprintf(stderr, "wye ctl: %.*s\n", STR_ARG(error));
        int failed = code == -1 && str_starts_with(error, S("no Wye answers")) ? 3 : 1;
        arena_free(arena); // error lives in it
        return failed;
    }
    const JsonValue *v = json_parse(arena, result, NULL);
    int status = json_bool(json_get(v, "failed"), false) ? 1 : 0;
    if (save_to && !status) {
        // The picture Wye kept, copied where the script wants it.
        Str kept = json_str(json_get(v, "file"), S("")), png;
        if (!kept.len || !os_read_file(arena, str_cstr(arena, kept), &png) ||
            !os_write_file(save_to, png)) {
            fprintf(stderr, "wye ctl: the picture could not be written to %s\n", save_to);
            status = 1;
        }
    }
    if (json) {
        printf("%.*s\n", STR_ARG(result));
    } else if (str_eq(method, S("thread.list"))) {
        for (u32 k = 0; v && k < v->item_count; k++) {
            const JsonValue *t = v->items[k];
            printf("%.*s  %-8.*s %.*s%s%.*s  %.*s\n", STR_ARG(json_str(json_get(t, "id"), S(""))),
                   STR_ARG(json_str(json_get(t, "state"), S(""))),
                   STR_ARG(json_str(json_get(t, "agent"), S(""))),
                   json_str(json_get(t, "branch"), S("")).len ? " on " : "",
                   STR_ARG(json_str(json_get(t, "branch"), S(""))),
                   STR_ARG(json_str(json_get(t, "title"), S(""))));
        }
    } else if (str_eq(method, S("actions"))) {
        for (u32 k = 0; v && k < v->item_count; k++) printf("%.*s\n", STR_ARG(v->items[k]->string));
    } else if (json_get(v, "id")) {
        printf("%.*s\n", STR_ARG(json_str(json_get(v, "id"), S(""))));
    } else if (json_get(v, "state")) {
        printf("%.*s%s\n", STR_ARG(json_str(json_get(v, "state"), S(""))),
               json_bool(json_get(v, "timed_out"), false) ? " (timed out)" : "");
        if (wait_cmd && json_bool(json_get(v, "timed_out"), false)) status = 1;
    } else {
        static const char *const keys[] = {"text", "diff", "value"};
        for (usize k = 0; k < ARRAY_LEN(keys); k++) {
            const JsonValue *x = json_get(v, keys[k]);
            if (!x) continue;
            Str s = json_str(x, S(""));
            fwrite(s.ptr, 1, s.len, stdout);
            if (s.len && s.ptr[s.len - 1] != '\n' && strcmp(keys[k], "diff") != 0) putchar('\n');
        }
        if (str_eq(method, S("ping")))
            printf("%.*s\n", STR_ARG(json_str(json_get(v, "root"), S(""))));
    }
    arena_free(arena);
    return status;
}
