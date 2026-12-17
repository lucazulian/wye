// The debug adapter client against tests/fake_dap.c, run as a real child process.
#include "test.h"

#include "debug/dap.h"
#include "language/rpc.h"
#include "platform/os.h"
#include "text/rope.h"

#include <stdlib.h>

#define PROGRAM "/tmp/wye fake/program.c"

typedef struct Fixture {
    DapSession *s;
    Arena *arena;
    ByteBuf out; // everything the host was given to show
    u32 terminals;
    char terminal[256];
    u32 answers;
    bool answer_ok;
    char answer[256];
    usize answer_len; // of the whole answer, which `answer` holds the start of
} Fixture;

static void on_output(void *user, const char *category, Str text) {
    Fixture *f = user;
    array_append(&f->out, (const u8 *)category, strlen(category));
    array_push(&f->out, ':');
    array_append(&f->out, (const u8 *)text.ptr, text.len);
}

static bool on_terminal(void *user, const DapTerminal *t) {
    Fixture *f = user;
    f->terminals++;
    snprintf(f->terminal, sizeof f->terminal, "%s|%s|%s|%s|%s", t->title, t->argv[0],
             t->argv[1] ? t->argv[1] : "", t->env[0] ? t->env[0] : "", t->env[1] ? t->env[1] : "");
    return true;
}

static void on_answer(void *user, bool ok, Str result) {
    Fixture *f = user;
    f->answers++;
    f->answer_ok = ok;
    f->answer_len = result.len;
    snprintf(f->answer, sizeof f->answer, "%.*s", (int)MIN(result.len, sizeof f->answer - 1),
             result.ptr);
}

static bool said(Fixture *f, const char *text) {
    return str_find((Str){(const char *)f->out.items, f->out.len}, str_from_cstr(text)) != STR_NPOS;
}

static Fixture *setup(void) {
    Fixture *f = calloc(1, sizeof *f);
    f->arena = arena_new(0);
    f->s = dap_new((DapHost){.user = f, .output = on_output, .run_in_terminal = on_terminal});
    return f;
}

// Starts the fake adapter on PROGRAM, with more members for the launch request.
static void start(Fixture *f, const char *more) {
    char *argv[] = {WYE_FAKE_DAP, NULL};
    Str args = str_fmt(f->arena, "{\"program\":\"" PROGRAM "\"%s%s}", *more ? "," : "", more);
    DapLaunch launch = {.argv = argv, .adapter = "fake", .arguments = args};
    CHECK(dap_start(f->s, &launch));
    CHECK(!dap_start(f->s, &launch)); // one run at a time
}

static void teardown(Fixture *f) {
    dap_free(f->s);
    array_free(&f->out);
    arena_free(f->arena);
    free(f);
}

#define WAIT_FOR(f, cond)                                                                          \
    do {                                                                                           \
        for (int i_ = 0; i_ < 10000 && !(cond); i_++) {                                            \
            dap_poll((f)->s);                                                                      \
            os_sleep_ms(1);                                                                        \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

// Stopped, and everything asked about the place has been answered.
static bool settled(Fixture *f) {
    DapSession *s = f->s;
    if (dap_state(s) != DAP_STOPPED || !dap_frame_count(s) || !dap_thread_count(s)) return false;
    if (dap_var_count(s) < 3) return false;
    for (u32 i = 0; i < dap_watch_count(s); i++)
        if (!dap_watch(s, i).value[0]) return false;
    return true;
}

static i64 var_named(DapSession *s, const char *name) {
    for (u32 i = 0; i < dap_var_count(s); i++)
        if (!strcmp(dap_var(s, i).name, name)) return i;
    return -1;
}

TEST(dap_session_life) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK_EQ(dap_state(s), DAP_OFF);
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    CHECK(dap_break_toggle(s, PROGRAM, 7));
    CHECK(dap_break_toggle(s, "/tmp/other.c", 0));
    CHECK_EQ(dap_break_verified(s, PROGRAM, 2), -1); // nobody was asked yet
    CHECK(dap_watch_add(s, S("counter")));
    CHECK(dap_watch_add(s, S("nonsense")));
    start(f, "");
    CHECK_EQ(dap_state(s), DAP_STARTING);
    u64 place = dap_place_serial(s);
    WAIT_FOR(f, settled(f));
    CHECK(dap_place_serial(s) != place);
    CHECK(said(f, "stdout:hello from the program"));
    CHECK(said(f, "console:fake adapter: launched"));
    CHECK(!said(f, "never shown"));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: breakpoint (breakpoint 1.1)"));
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("breakpoint"));
    CHECK_EQ(dap_break_verified(s, PROGRAM, 2), 1);
    CHECK_EQ(dap_break_verified(s, "/tmp/other.c", 0), 0);

    CHECK_EQ(dap_thread_count(s), 2);
    CHECK_STR(str_from_cstr(dap_thread(s, 1).name), S("worker"));
    CHECK_EQ(dap_current_thread(s), 1);
    CHECK_EQ(dap_frame_count(s), 1);
    DapFrame top = dap_frame(s, 0);
    CHECK_STR(str_from_cstr(top.name), S("main"));
    CHECK_STR(str_from_cstr(top.path), S(PROGRAM));
    CHECK_EQ(top.row, 2);

    // The frame's own variables are shown at once; the expensive scope is not.
    DapVar locals = dap_var(s, 0);
    CHECK(locals.scope && locals.expanded && locals.parent);
    CHECK_STR(str_from_cstr(locals.name), S("Locals"));
    DapVar counter = dap_var(s, 1);
    CHECK_STR(str_from_cstr(counter.name), S("counter"));
    CHECK_STR(str_from_cstr(counter.value), S("3"));
    CHECK_STR(str_from_cstr(counter.type), S("int"));
    CHECK_EQ(counter.depth, 1);
    CHECK(!counter.parent);
    DapVar globals = dap_var(s, dap_var_count(s) - 1);
    CHECK(globals.scope && !globals.expanded);

    CHECK_STR(str_from_cstr(dap_watch(s, 0).value), S("3"));
    CHECK(!dap_watch(s, 0).failed);
    CHECK(dap_watch(s, 1).failed);
    CHECK_STR(str_from_cstr(dap_watch(s, 1).value), S("no such thing"));

    dap_evaluate(s, S("counter * 2"), on_answer, f);
    WAIT_FOR(f, f->answers == 1);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("6"));
    dap_evaluate(s, S("what"), on_answer, f);
    WAIT_FOR(f, f->answers == 2);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("no such thing"));
    // What a person reads is shortened by the adapter; what the editor reads is asked whole.
    dap_evaluate(s, S("long"), on_answer, f);
    WAIT_FOR(f, f->answers == 3);
    CHECK(f->answer_ok);
    CHECK_EQ(f->answer_len, 103);
    dap_evaluate_whole(s, S("long"), on_answer, f);
    WAIT_FOR(f, f->answers == 4);
    CHECK(f->answer_ok);
    CHECK_EQ(f->answer_len, 100000);

    // Steps: over, into the call on line 5, out of it.
    dap_step_over(s);
    CHECK_EQ(dap_state(s), DAP_RUNNING);
    CHECK_EQ(dap_frame_count(s), 0);
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 3);
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("step"));
    CHECK_STR(str_from_cstr(dap_watch(s, 0).value), S("4"));
    dap_step_over(s);
    WAIT_FOR(f, settled(f));
    dap_step_in(s);
    WAIT_FOR(f, settled(f) && dap_frame_count(s) == 2);
    CHECK_STR(str_from_cstr(dap_frame(s, 0).name), S("inner"));
    CHECK_EQ(dap_frame(s, 1).row, 4);
    dap_select_frame(s, 1);
    CHECK_EQ(dap_current_frame(s), 1);
    WAIT_FOR(f, settled(f));
    dap_step_out(s);
    WAIT_FOR(f, settled(f) && dap_frame_count(s) == 1);

    // On to the second breakpoint, then to the end.
    dap_continue(s);
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 7);
    dap_continue(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    i64 code = 0;
    CHECK(dap_exit_code(s, &code));
    CHECK_EQ(code, 3);
    CHECK_STR(str_from_cstr(dap_status(s)), S("exited with code 3"));
    CHECK(said(f, "stdout:the program is done"));
    CHECK_EQ(dap_frame_count(s), 0);
    CHECK_EQ(dap_var_count(s), 0);
    CHECK_STR(str_from_cstr(dap_watch(s, 0).value), S(""));
    CHECK_EQ(dap_break_verified(s, PROGRAM, 2), -1);

    // The same session runs again, with what it kept.
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 2);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(s)), S("ended"));
    dap_evaluate(s, S("counter"), on_answer, f);
    CHECK_EQ(f->answers, 5);
    CHECK(!f->answer_ok);
    dap_evaluate_whole(s, S("counter"), on_answer, f);
    CHECK_EQ(f->answers, 6);
    CHECK(!f->answer_ok);
    teardown(f);
}

TEST(dap_variables_tree) {
    Fixture *f = setup();
    DapSession *s = f->s;
    dap_break_toggle(s, PROGRAM, 1);
    start(f, "");
    WAIT_FOR(f, settled(f) && dap_var_count(s) == 6);
    i64 point = var_named(s, "point");
    CHECK(point > 0 && dap_var(s, (u32)point).parent && !dap_var(s, (u32)point).expanded);
    dap_var_toggle(s, (u32)point);
    CHECK(dap_var(s, (u32)point).expanded);
    WAIT_FOR(f, dap_var_count(s) == 8);
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 1).name), S("x"));
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 1).value), S("20"));
    CHECK_EQ(dap_var(s, (u32)point + 1).depth, 2);
    dap_var_toggle(s, (u32)point + 2); // y
    WAIT_FOR(f, dap_var_count(s) == 9);
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 3).name), S("deep"));
    CHECK_EQ(dap_var(s, (u32)point + 3).depth, 3);
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 4).name), S("big"));
    dap_var_toggle(s, (u32)point + 1); // x has no members: nothing happens
    CHECK_EQ(dap_var_count(s), 9);

    // What was open stays open across a step, with the new values.
    dap_step_over(s);
    WAIT_FOR(f, settled(f) && dap_var_count(s) == 9);
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 1).value), S("30"));
    CHECK_STR(str_from_cstr(dap_var(s, (u32)point + 3).name), S("deep"));

    // Closing a row closes what is under it, and is remembered too.
    dap_var_toggle(s, (u32)point);
    CHECK_EQ(dap_var_count(s), 6);
    dap_step_over(s);
    WAIT_FOR(f, settled(f) && dap_var_count(s) == 6);
    os_sleep_ms(20);
    dap_poll(s);
    CHECK_EQ(dap_var_count(s), 6);

    // A long list is cut, and says so.
    i64 big = var_named(s, "big");
    dap_var_toggle(s, (u32)big);
    WAIT_FOR(f, dap_var_count(s) == 6 + DAP_MAX_CHILDREN + 1);
    DapVar last = dap_var(s, (u32)big + DAP_MAX_CHILDREN + 1);
    CHECK_STR(str_from_cstr(last.name), S("..."));
    CHECK_STR(str_from_cstr(last.value), S("1000 more not shown"));
    CHECK_STR(str_from_cstr(dap_var(s, (u32)big + 4).value), S("9"));
    dap_var_toggle(s, (u32)big);
    CHECK_EQ(dap_var_count(s), 6);

    // The expensive scope, when asked for.
    dap_var_toggle(s, dap_var_count(s) - 1);
    WAIT_FOR(f, dap_var_count(s) == 7);
    CHECK_STR(str_from_cstr(dap_var(s, 6).name), S("g_total"));

    // Another thread: a frame the adapter has no file for.
    dap_select_thread(s, 2);
    WAIT_FOR(f, dap_frame_count(s) == 1 && !strcmp(dap_frame(s, 0).name, "__wait"));
    CHECK_STR(str_from_cstr(dap_frame(s, 0).path), S(""));
    CHECK_EQ(dap_current_thread(s), 2);
    dap_var_toggle(s, 9999);
    dap_select_frame(s, 9999);
    teardown(f); // with the adapter still running
}

static Str lines_of(Fixture *f, const char *path) {
    u32 *rows;
    u32 n = dap_break_rows(f->s, path, f->arena, &rows);
    Str out = S("");
    for (u32 i = 0; i < n; i++) out = str_fmt(f->arena, "%.*s%u ", STR_ARG(out), rows[i]);
    return out;
}

TEST(dap_breakpoints_follow_edits) {
    Fixture *f = setup();
    DapSession *s = f->s;
    Buffer *buf = buf_new(1, S("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\n"));
    dap_breaks_attach(s, PROGRAM, buf);
    u64 serial = dap_breaks_serial(s);
    CHECK(dap_break_toggle(s, PROGRAM, 4));
    CHECK(dap_break_toggle(s, PROGRAM, 6));
    CHECK(dap_break_toggle(s, PROGRAM, 8));
    CHECK(!dap_break_toggle(s, PROGRAM, 8));
    CHECK(dap_breaks_serial(s) != serial);
    CHECK_STR(lines_of(f, PROGRAM), S("4 6 "));
    CHECK_EQ(dap_break_file_count(s), 1);
    CHECK_STR(str_from_cstr(dap_break_file(s, 0)), S(PROGRAM));

    // Lines added above move them; typing on their line does not.
    buf_edit(buf, 0, 0, S("new\nnew\n"));
    buf_edit(buf, rope_line_start(buf_text(buf), 6), rope_line_start(buf_text(buf), 6),
             S("typed "));
    serial = dap_breaks_serial(s);
    CHECK(dap_poll(s));
    CHECK(dap_breaks_serial(s) != serial);
    CHECK_STR(lines_of(f, PROGRAM), S("6 8 "));
    CHECK(!dap_poll(s));
    buf_edit(buf, 0, 4, S(""));
    CHECK_STR(lines_of(f, PROGRAM), S("5 7 "));

    // The adapter is told where they are now, and again when they move
    // while it runs: the program stops where the breakpoint went.
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 5);
    CHECK_EQ(dap_break_verified(s, PROGRAM, 5), 1);
    buf_edit(buf, buf_len(buf), buf_len(buf), S("tail\n"));
    dap_poll(s);
    CHECK_STR(lines_of(f, PROGRAM), S("5 7 "));
    u32 at = rope_line_start(buf_text(buf), 6);
    buf_edit(buf, at, at, S("pushed\n"));
    dap_poll(s);
    CHECK_STR(lines_of(f, PROGRAM), S("5 8 "));
    WAIT_FOR(f, dap_break_verified(s, PROGRAM, 8) == 1);
    dap_continue(s);
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 8);

    // Joining the two lines leaves one breakpoint.
    buf_edit(buf, rope_line_start(buf_text(buf), 5), rope_line_start(buf_text(buf), 8), S(""));
    dap_poll(s);
    CHECK_STR(lines_of(f, PROGRAM), S("5 "));
    // A breakpoint past the program's last line cannot be placed.
    CHECK(dap_break_toggle(s, PROGRAM, 10));
    WAIT_FOR(f, dap_break_verified(s, PROGRAM, 10) == 0);
    CHECK_EQ(dap_break_verified(s, PROGRAM, 5), 1);

    // Run to a row, once: no breakpoint is left there.
    dap_run_to(s, PROGRAM, 9);
    WAIT_FOR(f, settled(f) && dap_frame(s, 0).row == 9);
    CHECK_STR(lines_of(f, PROGRAM), S("5 10 "));
    WAIT_FOR(f, dap_break_verified(s, PROGRAM, 5) == 1);
    CHECK_EQ(dap_break_verified(s, PROGRAM, 9), -1);

    // The file closes: the rows stay. It opens again: they are anchors again.
    dap_breaks_detach(s, PROGRAM);
    buf_free(buf);
    dap_poll(s);
    CHECK_STR(lines_of(f, PROGRAM), S("5 10 "));
    buf = buf_new(1, S("a\nb\nc\nd\ne\nf\ng\n"));
    dap_breaks_attach(s, PROGRAM, buf);
    CHECK_STR(lines_of(f, PROGRAM), S("5 7 ")); // the second one was past the end
    buf_edit(buf, 0, 0, S("\n"));
    CHECK_STR(lines_of(f, PROGRAM), S("6 8 "));

    // Kept between runs of the editor.
    dap_watch_add(s, S("counter"));
    dap_watch_add(s, S("   "));
    CHECK_EQ(dap_watch_count(s), 1);
    ByteBuf saved = {0};
    dap_save(s, &saved);
    Fixture *g = setup();
    CHECK(dap_load(g->s, (Str){(const char *)saved.items, saved.len}));
    CHECK_STR(lines_of(g, PROGRAM), S("6 8 "));
    CHECK_EQ(dap_watch_count(g->s), 1);
    CHECK_STR(str_from_cstr(dap_watch(g->s, 0).expr), S("counter"));
    CHECK(!dap_load(g->s, S("[1, 2")));
    CHECK(dap_load(g->s, S("{\"breakpoints\":[{\"path\":\"relative.c\",\"rows\":[1]},"
                           "{\"path\":\"/x.c\",\"rows\":[-4, 1e30, \"a\", 3]}, 7]}")));
    CHECK_STR(lines_of(g, "/x.c"), S("3 "));
    CHECK_EQ(dap_break_file_count(g->s), 2);
    teardown(g);
    array_free(&saved);

    dap_breaks_clear(s);
    CHECK_STR(lines_of(f, PROGRAM), S(""));
    dap_watch_remove(s, 0);
    dap_watch_remove(s, 0);
    CHECK_EQ(dap_watch_count(s), 0);
    dap_breaks_detach(s, PROGRAM);
    buf_free(buf);
    teardown(f);
}

TEST(dap_adapter_crash_and_garbage) {
    static const struct {
        const char *fake, *status;
    } cases[] = {{"crash", "the debug adapter stopped unexpectedly"},
                 {"garbage", "the debug adapter sent something that is not its protocol"}};
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Fixture *f = setup();
        DapSession *s = f->s;
        dap_break_toggle(s, PROGRAM, 1);
        start(f, str_cstr(f->arena, str_fmt(f->arena, "\"fake\":\"%s\"", cases[i].fake)));
        WAIT_FOR(f, settled(f));
        dap_continue(s);
        dap_evaluate(s, S("counter"), on_answer, f); // never answered
        WAIT_FOR(f, dap_state(s) == DAP_OFF);
        CHECK_STR(str_from_cstr(dap_status(s)), str_from_cstr(cases[i].status));
        CHECK_EQ(f->answers, 1);
        CHECK(!f->answer_ok);
        CHECK(said(f, cases[i].status));
        CHECK_EQ(dap_frame_count(s), 0);
        // And it can be started again.
        start(f, "");
        WAIT_FOR(f, settled(f));
        teardown(f);
    }

    // An adapter that is not there, and one that refuses the program.
    Fixture *f = setup();
    char *missing[] = {"/nowhere/at/all/adapter", NULL};
    DapLaunch launch = {.argv = missing, .arguments = S("{}")};
    bool started = dap_start(f->s, &launch);
    if (started) {
        // Where a failed exec is only seen as the child ending.
        WAIT_FOR(f, dap_state(f->s) == DAP_OFF);
    }
    CHECK_EQ(dap_state(f->s), DAP_OFF);
    CHECK(dap_status(f->s)[0] != 0);
    start(f, "\"fake\":\"refuse\"");
    WAIT_FOR(f, dap_state(f->s) == DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(f->s)), S("cannot launch: no such program"));
    teardown(f);
}

TEST(dap_stops_of_other_kinds) {
    // On entry, without any breakpoint.
    Fixture *f = setup();
    DapSession *s = f->s;
    start(f, "\"stopOnEntry\":true");
    WAIT_FOR(f, settled(f));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: entry"));
    CHECK_EQ(dap_frame(s, 0).row, 0);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);

    // A crash of the program: the place shown is the first frame with a file.
    start(f, "\"fake\":\"segv\",\"lines\":6");
    WAIT_FOR(f, settled(f));
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("exception"));
    CHECK_STR(str_from_cstr(dap_stop_text(s)), S("EXC_BAD_ACCESS (code=1, address=0x0)"));
    CHECK_EQ(dap_frame_count(s), 2);
    CHECK_EQ(dap_current_frame(s), 1);
    CHECK_EQ(dap_frame(s, 1).row, 5);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);

    // A program that does not stop by itself.
    start(f, "\"fake\":\"loop\"");
    WAIT_FOR(f, dap_state(s) == DAP_RUNNING);
    dap_step_over(s); // nothing to step while it runs
    dap_pause(s);
    WAIT_FOR(f, settled(f));
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("pause"));
    CHECK_EQ(dap_frame(s, 0).row, 3);
    teardown(f);
}

TEST(dap_run_in_terminal) {
    Fixture *f = setup();
    start(f, "\"fake\":\"terminal\",\"cwd\":\"/tmp\",\"stopOnEntry\":true");
    WAIT_FOR(f, said(f, "console:terminal: ok"));
    CHECK_EQ(f->terminals, 1);
    CHECK_STR(str_from_cstr(f->terminal), S("program|/bin/echo|in the terminal|FAKE=1|GONE="));
    teardown(f);

    // A host without terminals says so to the adapter.
    f = setup();
    DapSession *bare = dap_new((DapHost){.user = f, .output = on_output});
    char *argv[] = {WYE_FAKE_DAP, NULL};
    DapLaunch launch = {.argv = argv, .arguments = S("{\"fake\":\"terminal\"}")};
    CHECK(dap_start(bare, &launch));
    for (int i = 0; i < 10000 && !said(f, "terminal: refused"); i++) {
        dap_poll(bare);
        os_sleep_ms(1);
    }
    CHECK(said(f, "console:terminal: refused"));
    dap_free(bare);
    teardown(f);
}

static Str sent_by(Fixture *f) {
    ByteBuf out = {0};
    dap_take_sent(f->s, &out);
    Str s = str_dup(f->arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static void feed(Fixture *f, const char *json) {
    ByteBuf framed = {0};
    rpc_frame(&framed, str_from_cstr(json));
    dap_feed(f->s, (Str){(const char *)framed.items, framed.len});
    array_free(&framed);
    dap_poll(f->s);
}

// Without a process: exactly what is written, and what is made of answers
// that are not what they should be.
TEST(dap_messages) {
    Fixture *f = setup();
    DapSession *s = f->s;
    dap_break_toggle(s, "/p/a.c", 3);
    DapLaunch launch = {.attach = true, .adapter = "x", .arguments = S("[not an object]")};
    dap_start_detached(s, &launch);
    Str sent = sent_by(f);
    CHECK(str_find(sent, S("\"command\":\"initialize\"")) != STR_NPOS);
    CHECK(str_find(sent, S("\"adapterID\":\"x\"")) != STR_NPOS);
    CHECK(str_find(sent, S("setBreakpoints")) == STR_NPOS); // not before "initialized"
    feed(f, "{\"type\":\"response\",\"request_seq\":1,\"success\":true,\"body\":{}}");
    sent = sent_by(f);
    CHECK(str_find(sent, S("\"command\":\"attach\",\"arguments\":{}")) != STR_NPOS);
    feed(f, "{\"type\":\"event\",\"event\":\"initialized\"}");
    sent = sent_by(f);
    CHECK(str_find(sent, S("\"source\":{\"name\":\"a.c\",\"path\":\"/p/a.c\"},"
                           "\"breakpoints\":[{\"line\":4}]")) != STR_NPOS);
    CHECK(str_find(sent, S("\"setExceptionBreakpoints\",\"arguments\":{\"filters\":[]}")) !=
          STR_NPOS);
    CHECK(str_find(sent, S("configurationDone")) == STR_NPOS); // the adapter did not offer it

    // A breakpoint the adapter places later.
    feed(f, "{\"type\":\"response\",\"request_seq\":3,\"success\":true,"
            "\"body\":{\"breakpoints\":[{\"id\":41,\"verified\":false}]}}");
    CHECK_EQ(dap_break_verified(s, "/p/a.c", 3), 0);
    feed(f, "{\"type\":\"event\",\"event\":\"breakpoint\",\"body\":{\"reason\":\"changed\","
            "\"breakpoint\":{\"id\":41,\"verified\":true}}}");
    CHECK_EQ(dap_break_verified(s, "/p/a.c", 3), 1);

    // A stop that names no thread, lists of the wrong shape, absurd numbers.
    feed(f, "{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":7}}");
    CHECK_EQ(dap_state(s), DAP_STOPPED);
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: stopped"));
    sent = sent_by(f);
    CHECK(str_find(sent, S("\"command\":\"threads\"")) != STR_NPOS);
    CHECK(str_find(sent, S("stackTrace")) == STR_NPOS);
    feed(f, "{\"type\":\"response\",\"request_seq\":5,\"success\":true,"
            "\"body\":{\"threads\":[{\"id\":9e99,\"name\":[]},{\"id\":2}]}}");
    CHECK_EQ(dap_thread_count(s), 2);
    CHECK_EQ(dap_current_thread(s), INT64_MAX);
    sent = sent_by(f);
    CHECK(str_find(sent, S("stackTrace")) != STR_NPOS);
    feed(f, "{\"type\":\"response\",\"request_seq\":6,\"success\":true,\"body\":{\"stackFrames\":"
            "[{\"id\":1,\"name\":\"f\",\"line\":-5,\"source\":{\"path\":\"relative.c\"}},"
            "{\"id\":2,\"line\":99999999999,\"source\":\"x\"}, 4, null]}}");
    CHECK_EQ(dap_frame_count(s), 4);
    CHECK_EQ(dap_frame(s, 0).row, 0);
    CHECK_EQ(dap_frame(s, 1).row, 0);
    CHECK_EQ(dap_current_frame(s), 0);
    CHECK_STR(str_from_cstr(dap_frame(s, 3).name), S(""));
    feed(f, "{\"type\":\"response\",\"request_seq\":7,\"success\":true,"
            "\"body\":{\"scopes\":[{\"name\":\"L\",\"variablesReference\":-3},7,"
            "{\"name\":\"M\",\"variablesReference\":5}]}}");
    CHECK_EQ(dap_var_count(s), 3);
    CHECK(!dap_var(s, 0).parent);
    dap_var_toggle(s, 2);
    feed(f, "{\"type\":\"response\",\"request_seq\":8,\"success\":true,"
            "\"body\":{\"variables\":{\"not\":\"a list\"}}}");
    CHECK_EQ(dap_var_count(s), 3);
    CHECK(dap_var(s, 2).expanded);

    // Answers nobody asked for, requests the client cannot serve, things that
    // are no message at all.
    feed(f, "{\"type\":\"response\",\"request_seq\":4242,\"success\":true}");
    feed(f, "{\"type\":\"response\",\"request_seq\":\"x\"}");
    feed(f, "{\"type\":\"request\",\"seq\":77,\"command\":\"startDebugging\"}");
    sent = sent_by(f);
    CHECK(str_find(sent, S("\"request_seq\":77,\"success\":false,\"command\":\"startDebugging\","
                           "\"message\":\"not supported\"")) != STR_NPOS);
    feed(f, "[]");
    feed(f, "{broken");
    feed(f, "{\"type\":\"event\",\"event\":\"output\",\"body\":{\"output\":\"still here\\n\"}}");
    CHECK(said(f, "console:still here"));
    CHECK_EQ(dap_state(s), DAP_STOPPED);

    // Too many of them, and the run is over.
    for (int i = 0; i < 20; i++) feed(f, "nonsense");
    CHECK_EQ(dap_state(s), DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(s)),
              S("the debug adapter sent something that is not its protocol"));

    // A header that makes no sense ends it at once.
    dap_start_detached(s, &launch);
    dap_feed(s, S("Content-Length: -1\r\n\r\n"));
    dap_poll(s);
    CHECK_EQ(dap_state(s), DAP_OFF);
    teardown(f);
}

TEST(dap_configurations) {
    Arena *a = arena_new(0);
    DapConfigs configs = {0};
    Str error = {0};
    Str json = S("// Debug configurations.\n"
                 "[\n"
                 "  { \"label\": \"tests\", \"adapter\": \"lldb-dap\", \"program\": \"build/t\",\n"
                 "    \"args\": [\"rope\", \"${workspaceFolder}/x\"], \"env\": { \"A\": \"1\" },\n"
                 "    \"stopOnEntry\": true, \"initCommands\": [\"settings set x y\"] },\n"
                 "  { \"name\": \"server\", \"type\": \"mine\", \"request\": \"attach\",\n"
                 "    \"command\": [\"/bin/sh\", \"-c\", \"adapter\"], \"pid\": 42,\n"
                 "    \"cwd\": \"/elsewhere\", \"env\": { \"B\": \"2\" } },\n"
                 "  \"not a configuration\",\n"
                 "  { \"program\": \"/abs/prog\", \"adapter\": \"nobody-has-this\" },\n"
                 "]\n");
    CHECK(dap_configs_load(&configs, json, true, a, &error));
    CHECK_EQ(configs.len, 3);
    CHECK_STR(configs.items[0].label, S("tests"));
    CHECK(!configs.items[0].attach && configs.items[0].project);
    CHECK_STR(dap_launch_arguments(&configs.items[0], "/my project", a),
              S("{\"program\":\"/my project/build/t\",\"args\":[\"rope\",\"/my project/x\"],"
                "\"env\":[\"A=1\"],\"stopOnEntry\":true,\"initCommands\":[\"settings set x y\"],"
                "\"cwd\":\"/my project\"}"));
    CHECK_STR(configs.items[1].label, S("server"));
    CHECK_STR(configs.items[1].adapter, S("mine"));
    CHECK(configs.items[1].attach);
    CHECK_STR(dap_launch_arguments(&configs.items[1], "/r", a),
              S("{\"pid\":42,\"cwd\":\"/elsewhere\",\"env\":{\"B\":\"2\"}}"));
    char **argv = dap_adapter_command(&configs.items[1], a, &error);
    CHECK(argv && !strcmp(argv[0], "/bin/sh") && !strcmp(argv[2], "adapter") && !argv[3]);
    CHECK_STR(configs.items[2].label, S("/abs/prog"));
    CHECK(!dap_adapter_command(&configs.items[2], a, &error));
    CHECK(str_find(error, S("nobody-has-this")) != STR_NPOS);
    dap_configs_free(&configs);

    // A command given by name is looked for in PATH, and said missing when it is not there.
    CHECK(dap_configs_load(&configs,
                           S("[{\"program\": \"p\", \"command\": [\"sh\", \"-c\", \"x\"]},"
                             " {\"program\": \"p\", \"command\": [\"wye-no-such-adapter\"]},"
                             " {\"program\": \"p\", \"adapter\": \"lldb\"},"
                             " {\"program\": \"p\", \"adapter\": \"gdb\"},"
                             " {\"program\": \"p\", \"adapter\": \"python\"}]"),
                           false, a, &error));
    CHECK_EQ(configs.len, 5);
    if (configs.len == 5) {
        argv = dap_adapter_command(&configs.items[0], a, &error);
        CHECK(argv && argv[0][0] == '/' && str_ends_with(str_from_cstr(argv[0]), S("/sh")));
        CHECK(!dap_adapter_command(&configs.items[1], a, &error));
        CHECK_STR(error, S("wye-no-such-adapter is not installed"));
        // The adapters built in: their command where the program is installed, and why not
        // where it is not. Which of the two depends on the machine; neither may be silent.
        static const char *const missing[] = {"lldb-dap is not installed", "gdb is not installed",
                                              "python3 is not installed"};
        for (u32 i = 0; i < 3; i++) {
            error = S("");
            argv = dap_adapter_command(&configs.items[2 + i], a, &error);
            if (argv)
                CHECK(argv[0] && argv[0][0] == '/');
            else
                CHECK_STR(error, str_from_cstr(missing[i]));
        }
        argv = dap_adapter_command(&configs.items[3], a, NULL); // no room for the reason
        if (argv) CHECK(argv[1] && !strcmp(argv[1], "--interpreter=dap"));
        argv = dap_adapter_command(&configs.items[4], a, NULL);
        if (argv) CHECK(argv[2] && !strcmp(argv[2], "debugpy.adapter"));
    }
    dap_configs_free(&configs);

    // debugpy starts from the interpreter the configuration names, or the one it is given,
    // and the program runs with the same.
    CHECK(dap_configs_load(&configs,
                           S("[{\"program\": \"p.py\", \"adapter\": \"debugpy\", \"python\": "
                             "\"/bin/sh\"},"
                             " {\"program\": \"p.py\", \"adapter\": \"python\"},"
                             " {\"program\": \"p.py\", \"adapter\": \"debugpy\", \"python\": "
                             "[\"/bin/sh\"]},"
                             " {\"program\": \"p\", \"python\": \"/bin/sh\"}]"),
                           false, a, &error));
    CHECK_EQ(configs.len, 4);
    if (configs.len == 4) {
        CHECK(dap_config_is_python(&configs.items[0]) && dap_config_is_python(&configs.items[1]));
        CHECK(!dap_config_is_python(&configs.items[3]));
        CHECK_STR(configs.items[0].python, S("/bin/sh"));
        argv = dap_adapter_command(&configs.items[0], a, &error);
        CHECK(argv && !strcmp(argv[0], "/bin/sh") && !strcmp(argv[1], "-m") &&
              !strcmp(argv[2], "debugpy.adapter") && !argv[3]);
        // Its own "python" goes to the adapter once, as it was written.
        CHECK_STR(dap_launch_arguments(&configs.items[0], "/r", a),
                  S("{\"program\":\"/r/p.py\",\"python\":\"/bin/sh\",\"cwd\":\"/r\"}"));
        // None of its own: the caller's, for the adapter and for the program.
        CHECK_EQ(configs.items[1].python.len, 0);
        CHECK_STR(dap_launch_arguments(&configs.items[1], "/r", a),
                  S("{\"program\":\"/r/p.py\",\"cwd\":\"/r\"}"));
        configs.items[1].python = S("/bin/sh");
        argv = dap_adapter_command(&configs.items[1], a, &error);
        CHECK(argv && !strcmp(argv[0], "/bin/sh") && !strcmp(argv[2], "debugpy.adapter"));
        CHECK_STR(dap_launch_arguments(&configs.items[1], "/r", a),
                  S("{\"program\":\"/r/p.py\",\"cwd\":\"/r\",\"python\":\"/bin/sh\"}"));
        // One that is not there is said, not replaced by another.
        configs.items[1].python = S("/nowhere/bin/python");
        CHECK(!dap_adapter_command(&configs.items[1], a, &error));
        CHECK_STR(error, S("the Python interpreter /nowhere/bin/python is not there"));
        // A list is debugpy's to read: the adapter starts as it would without, and the
        // caller's interpreter does not replace the list.
        CHECK_EQ(configs.items[2].python.len, 0);
        configs.items[2].python = S("/bin/sh");
        CHECK_STR(dap_launch_arguments(&configs.items[2], "/r", a),
                  S("{\"program\":\"/r/p.py\",\"python\":[\"/bin/sh\"],\"cwd\":\"/r\"}"));
        // Another adapter's "python" is only a member to pass on.
        CHECK_STR(dap_launch_arguments(&configs.items[3], "/r", a),
                  S("{\"program\":\"/r/p\",\"python\":\"/bin/sh\",\"cwd\":\"/r\"}"));
    }
    dap_configs_free(&configs);
    CHECK(dap_configs_load(&configs,
                           S("[{\"program\": \"p.py\", \"adapter\": \"debugpy\", \"python\": "
                             "\"/bin/sh\\u0000x\"}]"),
                           false, a, &error));
    CHECK_EQ(configs.items[0].python.len, 0);
    dap_configs_free(&configs);

    // The other shape, and files that are no list of configurations.
    CHECK(dap_configs_load(&configs, S("{\"configurations\":[{\"program\":\"p\"}]}"), false, a,
                           &error));
    CHECK_EQ(configs.len, 1);
    CHECK_STR(configs.items[0].adapter, S("lldb-dap"));
    CHECK(!dap_configs_load(&configs, S("{\"version\": 1}"), false, a, &error));
    CHECK(error.len > 0);
    CHECK(!dap_configs_load(&configs, S("[{"), false, a, &error));
    CHECK_EQ(configs.len, 1);
    dap_configs_free(&configs);
    arena_free(a);
}
