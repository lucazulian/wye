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

// Starts the fake adapter on PROGRAM, with more members for the launch request; a plain one
// says it can do nothing beyond breakpoints on lines.
static void start_adapter(Fixture *f, bool plain, const char *more) {
    char *argv[] = {WYE_FAKE_DAP, plain ? "--plain" : NULL, NULL};
    Str args = str_fmt(f->arena, "{\"program\":\"" PROGRAM "\"%s%s}", *more ? "," : "", more);
    DapLaunch launch = {.argv = argv, .adapter = "fake", .arguments = args};
    CHECK(dap_start(f->s, &launch));
    CHECK(!dap_start(f->s, &launch)); // one run at a time
}

static void start(Fixture *f, const char *more) {
    start_adapter(f, false, more);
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

// What settles a test: a request is owed until its answer is in, and nothing is owed after.
TEST(dap_awaiting_until_every_answer_is_in) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(!dap_awaiting(s));
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    start(f, "");
    CHECK(dap_awaiting(s));
    WAIT_FOR(f, settled(f) && !dap_awaiting(s));
    dap_evaluate(s, S("counter * 2"), on_answer, f);
    CHECK(dap_awaiting(s));
    CHECK_EQ(f->answers, 0);
    WAIT_FOR(f, !dap_awaiting(s));
    CHECK_EQ(f->answers, 1);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK(!dap_awaiting(s));
    teardown(f);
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
    feed(f, "{\"type\":\"request\",\"seq\":77,\"command\":\"handshake\"}");
    sent = sent_by(f);
    CHECK(str_find(sent, S("\"request_seq\":77,\"success\":false,\"command\":\"handshake\","
                           "\"message\":\"not supported\"")) != STR_NPOS);
    // A child session without its configuration is refused.
    feed(f, "{\"type\":\"request\",\"seq\":78,\"command\":\"startDebugging\","
            "\"arguments\":{\"request\":\"launch\"}}");
    CHECK(str_find(sent_by(f), S("\"request_seq\":78,\"success\":false,\"command\":"
                                 "\"startDebugging\",\"message\":\"a configuration and a "
                                 "request are needed\"")) != STR_NPOS);
    CHECK_EQ(dap_session_count(s), 1);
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

TEST(dap_breakpoint_settings) {
    Fixture *f = setup();
    DapSession *s = f->s;
    DapBreakSettings got;
    CHECK(!dap_break_settings(s, PROGRAM, 3, &got));
    DapBreakSettings when = {S("counter > 5"), S(""), S("")};
    CHECK(dap_break_set(s, PROGRAM, 3, &when)); // line 4: never more than 5 there
    CHECK(dap_break_set(s, PROGRAM, 6, &when)); // line 7: stops
    CHECK(dap_break_settings(s, PROGRAM, 6, &got));
    CHECK_STR(got.condition, S("counter > 5"));
    CHECK_STR(got.hit, S(""));
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 6);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);

    // A hit count, over laps of the program; the settings are replaced, not added to.
    dap_break_toggle(s, PROGRAM, 3);
    CHECK(!dap_break_settings(s, PROGRAM, 3, &got));
    DapBreakSettings third = {S(""), S("3"), S("")};
    CHECK(dap_break_set(s, PROGRAM, 6, &third));
    CHECK(dap_break_settings(s, PROGRAM, 6, &got));
    CHECK_STR(got.condition, S(""));
    start(f, "\"laps\":4");
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 6);
    dap_watch_add(s, S("counter"));
    dap_continue(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF); // the fourth lap does not stop
    CHECK(said(f, "stdout:the program is done"));

    // A log message logs instead of stopping, every lap.
    DapBreakSettings logs = {S("lap == 2"), S(""), S("at {counter} in lap {lap}")};
    CHECK(dap_break_set(s, PROGRAM, 6, &logs));
    start(f, "\"laps\":3");
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK(said(f, "console:at 7 in lap 2\n"));
    CHECK(!said(f, "in lap 1"));
    CHECK(!said(f, "in lap 3"));

    // Kept between sessions of the editor.
    ByteBuf saved = {0};
    dap_save(s, &saved);
    DapSession *again = dap_new((DapHost){0});
    CHECK(dap_load(again, (Str){(const char *)saved.items, saved.len}));
    CHECK(dap_break_settings(again, PROGRAM, 6, &got));
    CHECK_STR(got.condition, S("lap == 2"));
    CHECK_STR(got.log, S("at {counter} in lap {lap}"));
    dap_free(again);
    array_free(&saved);
    teardown(f);
}

TEST(dap_breakpoint_settings_an_adapter_does_not_take) {
    Fixture *f = setup();
    DapSession *s = f->s;
    DapBreakSettings when = {S("counter > 5"), S("2"), S("")};
    CHECK(dap_break_set(s, PROGRAM, 1, &when));
    start_adapter(f, true, ""); // it exits if it is sent what it did not say it takes
    WAIT_FOR(f, settled(f));
    CHECK_EQ(dap_frame(s, 0).row, 1);
    CHECK(said(f, "console:fake does not take conditions on breakpoints: ignored"));
    CHECK(said(f, "fake does not take hit counts on breakpoints: ignored"));
    CHECK(!dap_can_set_variable(s));
    CHECK(!dap_can_data_break(s));
    CHECK(!dap_can_disassemble(s));
    dap_var_set(s, 0, S("1"), on_answer, f);
    CHECK_EQ(f->answers, 1);
    CHECK(!f->answer_ok);
    CHECK(dap_func_break_add(s, S("inner"), NULL));
    CHECK(said(f, "takes no breakpoints on functions"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

static usize said_count(Fixture *f, const char *text) {
    Str out = {(const char *)f->out.items, f->out.len}, what = str_from_cstr(text);
    usize n = 0;
    for (usize at = str_find(out, what); at != STR_NPOS; n++) {
        out = str_sub(out, at + what.len, out.len);
        at = str_find(out, what);
    }
    return n;
}

static bool has(Str sent, const char *text) {
    return str_find(sent, str_from_cstr(text)) != STR_NPOS;
}

// The seq of the last request of a kind in what was sent, or -1.
static i64 seq_of(Str sent, const char *command) {
    char key[96];
    snprintf(key, sizeof key, "\"command\":\"%s\"", command);
    i64 seq = -1;
    for (usize at = str_find(sent, str_from_cstr(key)); at != STR_NPOS;) {
        usize from = at;
        while (from > 0 && sent.ptr[from - 1] != '{') from--;
        Str head = str_sub(sent, from, at);
        if (str_starts_with(head, S("\"seq\":"))) seq = strtoll(head.ptr + 6, NULL, 10);
        Str rest = str_sub(sent, at + 1, sent.len);
        usize next = str_find(rest, str_from_cstr(key));
        at = next == STR_NPOS ? STR_NPOS : at + 1 + next;
    }
    return seq;
}

// An adapter that takes log messages, breakpoints on functions and on data, but neither
// conditions nor hit counts; it has answered "initialize" and not yet said "initialized".
static void start_detached(Fixture *f) {
    DapLaunch launch = {.attach = true, .adapter = "x", .arguments = S("{}")};
    dap_start_detached(f->s, &launch);
    sent_by(f);
    feed(f, "{\"type\":\"response\",\"request_seq\":1,\"success\":true,\"body\":{"
            "\"supportsLogPoints\":true,\"supportsFunctionBreakpoints\":true,"
            "\"supportsDataBreakpoints\":true}}");
}

// Without a process: what the settings of breakpoints are sent as, and when.
TEST(dap_breakpoint_setting_messages) {
    Fixture *f = setup();
    DapSession *s = f->s;
    u64 serial = dap_breaks_serial(s);
    DapBreakSettings when = {S("  x > 1 "), S("3"), S("at {x}")};
    CHECK(dap_break_set(s, "/p/a.c", 2, &when));
    CHECK(dap_breaks_serial(s) > serial);
    CHECK(dap_poll(s));
    CHECK(!dap_poll(s));
    CHECK(dap_break_toggle(s, "/p/a.c", 5));
    CHECK(dap_breaks_serial(s) > serial + 1); // a serial only grows
    DapBreakSettings seven = {S(" "), S(""), S("seven")};
    serial = dap_breaks_serial(s);
    CHECK(dap_break_set(s, "/p/a.c", 7, &seven));
    CHECK(dap_breaks_serial(s) > serial);
    DapBreakSettings nul = {(Str){"a\0b", 3}, S(""), S("")};
    CHECK(dap_break_set(s, "/p/b.c", 0, &nul));
    DapBreakSettings got;
    CHECK(dap_break_settings(s, "/p/a.c", 2, &got));
    CHECK_STR(got.condition, S("x > 1"));
    CHECK_STR(got.hit, S("3"));
    CHECK(dap_break_settings(s, "/p/a.c", 7, &got));
    CHECK_STR(got.condition, S(""));
    CHECK_STR(got.log, S("seven"));
    CHECK(dap_break_settings(s, "/p/b.c", 0, &got));
    CHECK_STR(got.condition, S("")); // a NUL makes no setting
    dap_poll(s);
    serial = dap_breaks_serial(s);
    DapBreakSettings counted = {S("n == 1"), S("2"), S("not for functions")};
    CHECK(dap_func_break_add(s, S(" f "), &counted));
    CHECK(dap_breaks_serial(s) > serial);
    CHECK(dap_poll(s));
    CHECK(!dap_poll(s));
    CHECK(dap_func_break_add(s, S("g"), NULL));
    CHECK(!dap_func_break_add(s, S("g"), NULL)); // once, wherever it is in the list
    CHECK_STR(str_from_cstr(dap_func_break(s, 0).name), S("f"));
    CHECK_STR(str_from_cstr(dap_func_break(s, 0).hit), S("2"));
    CHECK_STR(str_from_cstr(dap_func_break(s, 1).condition), S(""));
    CHECK_STR(str_from_cstr(dap_func_break(s, 2).name), S(""));
    CHECK_EQ(dap_func_break(s, 2).verified, -1);

    start_detached(f);
    feed(f, "{\"type\":\"event\",\"event\":\"initialized\"}");
    Str sent = sent_by(f);
    CHECK(has(sent, "\"path\":\"/p/a.c\"},\"breakpoints\":[{\"line\":3,\"logMessage\":"
                    "\"at {x}\"},{\"line\":6},{\"line\":8,\"logMessage\":\"seven\"}]"));
    CHECK(has(sent, "\"path\":\"/p/b.c\"},\"breakpoints\":[{\"line\":1}]"));
    CHECK(has(sent, "\"command\":\"setFunctionBreakpoints\",\"arguments\":{\"breakpoints\":"
                    "[{\"name\":\"f\"},{\"name\":\"g\"}]}"));
    CHECK_EQ(said_count(f, "x does not take conditions on breakpoints: ignored"), 1);
    CHECK_EQ(said_count(f, "x does not take hit counts on breakpoints: ignored"), 1);
    CHECK_EQ(said_count(f, "does not take"), 2);

    // What the adapter says of functions holds until the list changes.
    char answer[160];
    snprintf(answer, sizeof answer,
             "{\"type\":\"response\",\"request_seq\":%lld,\"success\":true,\"body\":"
             "{\"breakpoints\":[{\"verified\":true},{\"verified\":true}]}}",
             (long long)seq_of(sent, "setFunctionBreakpoints"));
    feed(f, answer);
    CHECK_EQ(dap_func_break(s, 0).verified, 1);
    CHECK_EQ(dap_func_break(s, 1).verified, 1);
    CHECK(dap_func_break_add(s, S("h"), NULL));
    CHECK_EQ(dap_func_break(s, 0).verified, -1);
    CHECK_EQ(dap_func_break(s, 1).verified, -1);

    // A change is sent at once, and what the adapter does not take is said once a run.
    sent_by(f);
    DapBreakSettings hit = {S(""), S("4"), S("")};
    CHECK(dap_break_set(s, "/p/a.c", 5, &hit));
    CHECK(has(sent_by(f), "\"breakpoints\":[{\"line\":3,\"logMessage\":\"at {x}\"},"
                          "{\"line\":6},{\"line\":8,\"logMessage\":\"seven\"}]"));
    CHECK_EQ(said_count(f, "does not take"), 2);
    serial = dap_breaks_serial(s);
    dap_func_break_remove(s, 3);
    CHECK_EQ(dap_breaks_serial(s), serial);
    CHECK_EQ(sent_by(f).len, 0);
    dap_poll(s);
    dap_func_break_remove(s, 0);
    CHECK(dap_breaks_serial(s) > serial);
    CHECK(dap_poll(s));
    CHECK(has(sent_by(f), "\"arguments\":{\"breakpoints\":[{\"name\":\"g\"},{\"name\":\"h\"}]}"));

    // Cleared, and the files are forgotten once the adapter knows.
    CHECK_EQ(dap_break_file_count(s), 2);
    serial = dap_breaks_serial(s);
    dap_breaks_clear(s);
    CHECK(dap_breaks_serial(s) > serial);
    sent = sent_by(f);
    CHECK(has(sent, "\"path\":\"/p/a.c\"},\"breakpoints\":[],"));
    CHECK(has(sent, "\"path\":\"/p/b.c\"},\"breakpoints\":[],"));
    CHECK_EQ(dap_break_file_count(s), 0);

    // The next run is told again, and only once it is ready.
    for (int i = 0; i < 20; i++) feed(f, "nonsense");
    CHECK_EQ(dap_state(s), DAP_OFF);
    CHECK(dap_break_set(s, "/p/a.c", 1, &when));
    start_detached(f);
    sent_by(f);
    CHECK(dap_func_break_add(s, S("late"), NULL));
    CHECK_EQ(sent_by(f).len, 0);
    feed(f, "{\"type\":\"event\",\"event\":\"initialized\"}");
    sent = sent_by(f);
    CHECK(has(sent, "\"breakpoints\":[{\"line\":2,\"logMessage\":\"at {x}\"}]"));
    CHECK(has(sent, "[{\"name\":\"g\"},{\"name\":\"h\"},{\"name\":\"late\"}]"));
    CHECK_EQ(said_count(f, "does not take conditions"), 2);
    CHECK_EQ(said_count(f, "does not take hit counts"), 2);
    teardown(f);
}

static void answer(Fixture *f, Str sent, const char *command, const char *rest) {
    char json[512];
    snprintf(json, sizeof json, "{\"type\":\"response\",\"request_seq\":%lld,%s}",
             (long long)seq_of(sent, command), rest);
    feed(f, json);
}

// Without a process: breakpoints on data asked for, sent, answered and dropped.
TEST(dap_data_breakpoint_messages) {
    Fixture *f = setup();
    DapSession *s = f->s;
    start_detached(f);
    feed(f, "{\"type\":\"event\",\"event\":\"initialized\"}");
    feed(f, "{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"step\","
            "\"threadId\":1}}");
    Str sent = sent_by(f);
    answer(f, sent, "threads",
           "\"success\":true,\"body\":{\"threads\":[{\"id\":1,\"name\":\"t\"}]}");
    Str more = sent_by(f);
    sent = str_fmt(f->arena, "%.*s%.*s", STR_ARG(sent), STR_ARG(more));
    answer(f, sent, "stackTrace",
           "\"success\":true,\"body\":{\"stackFrames\":[{\"id\":1,\"name\":\"main\",\"line\":3,"
           "\"source\":{\"path\":\"/p/a.c\"}}]}");
    answer(
        f, sent_by(f), "scopes",
        "\"success\":true,\"body\":{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":5}]}");
    CHECK_EQ(dap_state(s), DAP_STOPPED);
    CHECK_EQ(dap_var_count(s), 1); // the first scope opens by itself
    answer(f, sent_by(f), "variables",
           "\"success\":true,\"body\":{\"variables\":[{\"name\":\"a\",\"value\":\"1\"},"
           "{\"name\":\"b\",\"value\":\"{...}\",\"variablesReference\":7}]}");
    dap_var_toggle(s, 2);
    answer(f, sent_by(f), "variables",
           "\"success\":true,\"body\":{\"variables\":[{\"name\":\"c\",\"value\":\"3\"}]}");
    CHECK_EQ(dap_var_count(s), 4);
    CHECK_STR(str_from_cstr(dap_var(s, 3).name), S("c"));

    // Asked of the members it is one of, by name.
    dap_data_break_add(s, 3, on_answer, f);
    sent = sent_by(f);
    CHECK(has(sent, "\"command\":\"dataBreakpointInfo\",\"arguments\":{\"variablesReference\":7,"
                    "\"name\":\"c\"}"));
    answer(f, sent, "dataBreakpointInfo",
           "\"success\":true,\"body\":{\"dataId\":\"id-c\",\"description\":\"c (4 bytes)\"}");
    CHECK_EQ(f->answers, 1);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("c (4 bytes)"));
    CHECK(has(sent_by(f), "\"command\":\"setDataBreakpoints\",\"arguments\":{\"breakpoints\":"
                          "[{\"dataId\":\"id-c\",\"accessType\":\"write\"}]}"));
    CHECK_EQ(dap_data_break(s, 0).verified, -1); // until the adapter answers
    u64 serial = dap_breaks_serial(s);
    dap_data_break_add(s, 1, on_answer, f);
    sent = sent_by(f);
    CHECK(has(sent, "\"variablesReference\":5,\"name\":\"a\""));
    answer(f, sent, "dataBreakpointInfo", "\"success\":true,\"body\":{\"dataId\":\"id-a\"}");
    CHECK(dap_breaks_serial(s) > serial);
    CHECK_STR(str_from_cstr(f->answer), S("id-a")); // no description: its id
    sent = sent_by(f);
    CHECK(has(sent, "[{\"dataId\":\"id-c\",\"accessType\":\"write\"},"
                    "{\"dataId\":\"id-a\",\"accessType\":\"write\"}]"));
    dap_data_break_add(s, 2, on_answer, f);
    answer(f, sent_by(f), "dataBreakpointInfo", "\"success\":true,\"body\":{\"dataId\":\"id-b\"}");
    sent = sent_by(f);
    answer(f, sent, "setDataBreakpoints",
           "\"success\":true,\"body\":{\"breakpoints\":[{\"verified\":true},{\"verified\":true},"
           "{\"verified\":true}]}");
    CHECK_EQ(dap_data_break(s, 0).verified, 1);
    CHECK_EQ(dap_data_break(s, 1).verified, 1);
    CHECK_EQ(dap_data_break(s, 2).verified, 1);
    CHECK_STR(str_from_cstr(dap_data_break(s, 1).description), S("id-a"));
    CHECK_EQ(dap_data_break(s, 3).verified, -1);

    // What cannot be watched, and why.
    dap_data_break_add(s, 1, on_answer, f);
    answer(f, sent_by(f), "dataBreakpointInfo", "\"success\":true,\"body\":{\"dataId\":\"id-a\"}");
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("already watched"));
    const char *refused[][2] = {
        {"\"success\":true,\"body\":{\"dataId\":null,\"description\":\"a is in a register\"}",
         "a is in a register"},
        {"\"success\":true,\"body\":{\"dataId\":5}", "this cannot be watched"},
        {"\"success\":true,\"body\":{\"dataId\":\"\"}", "this cannot be watched"},
        {"\"success\":true,\"body\":{}", "this cannot be watched"},
        {"\"success\":false,\"message\":\"no\",\"body\":{\"dataId\":\"id-x\"}", "no"},
    };
    for (usize i = 0; i < ARRAY_LEN(refused); i++) {
        dap_data_break_add(s, 3, on_answer, f);
        answer(f, sent_by(f), "dataBreakpointInfo", refused[i][0]);
        CHECK(!f->answer_ok);
        CHECK_STR(str_from_cstr(f->answer), str_from_cstr(refused[i][1]));
    }
    for (u32 i = 4; i < 6; i++) {
        dap_data_break_add(s, i, on_answer, f); // past the last row
        CHECK_STR(str_from_cstr(f->answer), S("choose a variable while the program is stopped"));
    }
    CHECK_EQ(sent_by(f).len, 0);
    CHECK_EQ(dap_data_break_count(s), 3);

    // One dropped: the rest is sent again, and is not known to be set until answered.
    serial = dap_breaks_serial(s);
    dap_data_break_remove(s, 3);
    CHECK_EQ(dap_breaks_serial(s), serial);
    CHECK_EQ(sent_by(f).len, 0);
    dap_poll(s);
    dap_data_break_remove(s, 0);
    CHECK(dap_breaks_serial(s) > serial);
    CHECK(dap_poll(s));
    CHECK_EQ(dap_data_break_count(s), 2);
    CHECK_EQ(dap_data_break(s, 0).verified, -1);
    CHECK_EQ(dap_data_break(s, 1).verified, -1);
    CHECK(has(sent_by(f), "\"breakpoints\":[{\"dataId\":\"id-a\",\"accessType\":\"write\"},"
                          "{\"dataId\":\"id-b\",\"accessType\":\"write\"}]"));

    // Nothing is sent while the run ends.
    dap_stop(s);
    CHECK_EQ(dap_state(s), DAP_ENDING);
    sent_by(f);
    dap_data_break_remove(s, 0);
    CHECK_EQ(dap_data_break_count(s), 1);
    CHECK(!has(sent_by(f), "setDataBreakpoints"));
    teardown(f);
}

// As many breakpoints as a file and the list of functions hold, and not one more.
TEST(dap_breakpoint_limits) {
    Fixture *f = setup();
    DapSession *s = f->s;
    bool all = true;
    for (u32 i = 0; i < DAP_MAX_BREAKS; i++) all &= dap_break_toggle(s, "/p/a.c", i);
    CHECK(all);
    CHECK(!dap_break_toggle(s, "/p/a.c", DAP_MAX_BREAKS));
    DapBreakSettings when = {S("c"), S(""), S("")};
    CHECK(!dap_break_set(s, "/p/a.c", DAP_MAX_BREAKS, &when));
    CHECK(dap_break_set(s, "/p/a.c", 3, &when)); // one that is there
    CHECK(!dap_break_set(s, "", 3, &when));      // no file
    u32 *rows;
    CHECK_EQ(dap_break_rows(s, "/p/a.c", f->arena, &rows), DAP_MAX_BREAKS);
    for (u32 i = 0; i < DAP_MAX_BREAKS; i++) {
        char name[16];
        snprintf(name, sizeof name, "f%u", i);
        all &= dap_func_break_add(s, str_from_cstr(name), NULL);
    }
    CHECK(all);
    CHECK(!dap_func_break_add(s, S("one more"), NULL));
    CHECK_EQ(dap_func_break_count(s), DAP_MAX_BREAKS);
    teardown(f);
}

// Lines joined leave one breakpoint: the first, with the settings of the first that has any.
TEST(dap_breakpoint_settings_on_joined_lines) {
    Fixture *f = setup();
    DapSession *s = f->s;
    Buffer *buf = buf_new(1, S("l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\n"));
    dap_breaks_attach(s, PROGRAM, buf);
    DapBreakSettings a = {S("a"), S("5"), S("log a")}, b = {S("b"), S(""), S("")};
    DapBreakSettings c = {S("c"), S(""), S("")}, d = {S(""), S("7"), S("")};
    DapBreakSettings e = {S(""), S("8"), S("log e")};
    CHECK(dap_break_toggle(s, PROGRAM, 1));
    CHECK(dap_break_set(s, PROGRAM, 2, &a));
    CHECK(dap_break_set(s, PROGRAM, 4, &b));
    CHECK(dap_break_set(s, PROGRAM, 5, &c));
    CHECK(dap_break_set(s, PROGRAM, 7, &d));
    CHECK(dap_break_set(s, PROGRAM, 8, &e));

    // Typing on their lines moves none of them.
    buf_edit(buf, rope_line_start(buf_text(buf), 4) + 1, rope_line_start(buf_text(buf), 4) + 1,
             S("typed"));
    u64 serial = dap_breaks_serial(s);
    u32 *rows;
    CHECK_EQ(dap_break_rows(s, PROGRAM, f->arena, &rows), 6);
    CHECK_EQ(dap_breaks_serial(s), serial);

    // A line added above is seen by whichever is asked first.
    buf_edit(buf, 0, 0, S("new\n"));
    DapBreakSettings got;
    CHECK(dap_break_settings(s, PROGRAM, 3, &got));
    CHECK_STR(got.condition, S("a"));
    CHECK(dap_breaks_serial(s) > serial);
    buf_edit(buf, 0, 0, S("new\n"));
    DapBreakSettings e2 = {S(""), S("9"), S("log e2")};
    CHECK(dap_break_set(s, PROGRAM, 10, &e2));
    CHECK(dap_break_settings(s, PROGRAM, 10, &got));
    CHECK_STR(got.hit, S("9"));
    CHECK_STR(lines_of(f, PROGRAM), S("3 4 6 7 9 10 "));
    buf_edit(buf, 0, 8, S(""));
    CHECK_STR(lines_of(f, PROGRAM), S("1 2 4 5 7 8 "));

    const Rope *text = buf_text(buf);
    buf_edit(buf, rope_line_start(text, 8) - 1, rope_line_start(text, 8), S(""));
    text = buf_text(buf);
    buf_edit(buf, rope_line_start(text, 5) - 1, rope_line_start(text, 5), S(""));
    text = buf_text(buf);
    buf_edit(buf, rope_line_start(text, 2) - 1, rope_line_start(text, 2), S(""));
    CHECK_STR(lines_of(f, PROGRAM), S("1 3 5 "));
    CHECK(dap_break_settings(s, PROGRAM, 1, &got));
    CHECK_STR(got.condition, S("a"));
    CHECK_STR(got.hit, S("5"));
    CHECK_STR(got.log, S("log a"));
    CHECK(dap_break_settings(s, PROGRAM, 3, &got));
    CHECK_STR(got.condition, S("b"));
    CHECK(dap_break_settings(s, PROGRAM, 5, &got));
    CHECK_STR(got.hit, S("7"));
    CHECK_STR(got.log, S(""));
    dap_breaks_detach(s, PROGRAM);
    buf_free(buf);

    // Text replaced around one breakpoint moves that one alone.
    Buffer *other = buf_new(1, S("l0\nl1\nl2\nl3\nl4\nl5\n"));
    dap_breaks_attach(s, "/p/other.c", other);
    CHECK(dap_break_toggle(s, "/p/other.c", 1));
    CHECK(dap_break_toggle(s, "/p/other.c", 4));
    buf_edit(other, 0, rope_line_start(buf_text(other), 2), S("x\ny\n"));
    serial = dap_breaks_serial(s);
    CHECK_EQ(dap_break_rows(s, "/p/other.c", f->arena, &rows), 2);
    CHECK(rows[0] != 1);
    CHECK_EQ(rows[1], 4);
    CHECK(dap_breaks_serial(s) > serial);
    dap_breaks_detach(s, "/p/other.c");
    buf_free(other);

    // Rows past the end of the file it opens as are its last line.
    CHECK(dap_break_toggle(s, "/p/short.c", 3));
    CHECK(dap_break_toggle(s, "/p/short.c", 20));
    Buffer *small = buf_new(1, S("a\nb\nc"));
    dap_breaks_attach(s, "/p/short.c", small);
    CHECK_STR(lines_of(f, "/p/short.c"), S("2 "));
    dap_breaks_detach(s, "/p/short.c");
    buf_free(small);
    // Alone there, it stays on that line when text is added after it.
    CHECK(dap_break_toggle(s, "/p/tail.c", 9));
    Buffer *tail = buf_new(1, S("a\nb\nc"));
    dap_breaks_attach(s, "/p/tail.c", tail);
    buf_edit(tail, buf_len(tail), buf_len(tail), S("\nd"));
    CHECK_STR(lines_of(f, "/p/tail.c"), S("2 "));
    dap_breaks_detach(s, "/p/tail.c");
    buf_free(tail);
    teardown(f);
}

TEST(dap_function_breakpoints) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(dap_func_break_add(s, S("inner"), NULL));
    CHECK(!dap_func_break_add(s, S("inner"), NULL)); // once
    CHECK(!dap_func_break_add(s, S(""), NULL));
    DapBreakSettings when = {S("counter == 2"), S(""), S("")};
    CHECK(dap_func_break_add(s, S("nowhere"), &when));
    CHECK_EQ(dap_func_break_count(s), 2);
    CHECK_STR(str_from_cstr(dap_func_break(s, 1).condition), S("counter == 2"));
    CHECK_EQ(dap_func_break(s, 0).verified, -1);
    start(f, "");
    WAIT_FOR(f, settled(f) && dap_frame_count(s) == 2);
    CHECK_STR(str_from_cstr(dap_frame(s, 0).name), S("inner"));
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("function breakpoint"));
    CHECK_EQ(dap_func_break(s, 0).verified, 1);
    CHECK_EQ(dap_func_break(s, 1).verified, 0);
    dap_func_break_remove(s, 0);
    CHECK_EQ(dap_func_break_count(s), 1);
    CHECK(dap_func_break_add(s, S("inner"), NULL));
    WAIT_FOR(f, dap_func_break(s, 0).verified == 0 && dap_func_break(s, 1).verified == 1);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_EQ(dap_func_break(s, 0).verified, -1); // not known without a run
    CHECK_EQ(dap_func_break(s, 1).verified, -1);
    dap_func_break_remove(s, 1);

    ByteBuf saved = {0};
    dap_save(s, &saved);
    DapSession *again = dap_new((DapHost){0});
    CHECK(dap_load(again, (Str){(const char *)saved.items, saved.len}));
    CHECK_EQ(dap_func_break_count(again), 1);
    CHECK_STR(str_from_cstr(dap_func_break(again, 0).name), S("nowhere"));
    CHECK_STR(str_from_cstr(dap_func_break(again, 0).condition), S("counter == 2"));
    dap_free(again);
    array_free(&saved);
    teardown(f);
}

TEST(dap_data_breakpoints) {
    Fixture *f = setup();
    DapSession *s = f->s;
    dap_data_break_add(s, 0, on_answer, f); // nothing runs
    CHECK_EQ(f->answers, 1);
    CHECK(!f->answer_ok);
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK(dap_can_data_break(s));
    dap_data_break_add(s, 0, on_answer, f); // the scope "Locals"
    CHECK_EQ(f->answers, 2);
    CHECK(!f->answer_ok);
    dap_data_break_add(s, (u32)var_named(s, "name"), on_answer, f);
    WAIT_FOR(f, f->answers == 3);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("only counter can be watched"));
    dap_data_break_add(s, (u32)var_named(s, "counter"), on_answer, f);
    WAIT_FOR(f, f->answers == 4);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("counter (4 bytes)"));
    CHECK_EQ(dap_data_break_count(s), 1);
    WAIT_FOR(f, dap_data_break(s, 0).verified == 1);
    dap_data_break_add(s, (u32)var_named(s, "counter"), on_answer, f);
    WAIT_FOR(f, f->answers == 5);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("already watched"));

    dap_break_toggle(s, PROGRAM, 2);
    dap_continue(s);
    WAIT_FOR(f, settled(f) && dap_frame(s, 0).row == 3);
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("data breakpoint"));
    u64 serial = dap_breaks_serial(s);
    dap_data_break_remove(s, 1); // there is no second one
    CHECK_EQ(dap_data_break_count(s), 1);
    dap_data_break_remove(s, 0);
    CHECK_EQ(dap_data_break_count(s), 0);
    CHECK(dap_breaks_serial(s) != serial);

    // They last as long as the run.
    dap_data_break_add(s, (u32)var_named(s, "counter"), on_answer, f);
    WAIT_FOR(f, f->answers == 6 && dap_data_break(s, 0).verified == 1);
    CHECK_EQ(dap_data_break_count(s), 1);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_EQ(dap_data_break_count(s), 0);
    dap_data_break_add(s, 0, NULL, NULL);
    CHECK_EQ(dap_data_break_count(s), 0);
    teardown(f);
}

TEST(dap_set_variable_lldb20) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    start(f, "\"fake\":\"lldb20\"");
    WAIT_FOR(f, settled(f));
    u32 name = (u32)var_named(s, "name");
    dap_var_set(s, name, S("\"editor\""), on_answer, f);
    WAIT_FOR(f, f->answers == 1);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("\"editor\""));
    CHECK_STR(str_from_cstr(dap_var(s, name).value), S("\"editor\""));
    teardown(f);
}

TEST(dap_set_variable) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    CHECK(dap_watch_add(s, S("name")));
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK(dap_can_set_variable(s));
    i64 name = var_named(s, "name");
    CHECK_STR(str_from_cstr(dap_var(s, (u32)name).value), S("\"wye\""));
    dap_var_set(s, (u32)name, S("\"editor\""), on_answer, f);
    WAIT_FOR(f, f->answers == 1);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("\"editor\""));
    CHECK_STR(str_from_cstr(dap_var(s, (u32)name).value), S("\"editor\""));
    WAIT_FOR(f, !strcmp(dap_watch(s, 0).value, "\"editor\""));

    dap_var_set(s, (u32)name, S("12"), on_answer, f);
    WAIT_FOR(f, f->answers == 2);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("not a string"));
    CHECK_STR(str_from_cstr(dap_var(s, (u32)name).value), S("\"editor\""));
    dap_var_set(s, (u32)var_named(s, "counter"), S("1"), on_answer, f);
    WAIT_FOR(f, f->answers == 3);
    CHECK(!f->answer_ok);
    dap_var_set(s, 0, S("1"), on_answer, f); // a scope
    CHECK_EQ(f->answers, 4);
    CHECK(!f->answer_ok);

    // A hover asks in its own context, which shows what a watch would not.
    dap_evaluate(s, S("g_total"), on_answer, f);
    WAIT_FOR(f, f->answers == 5);
    CHECK(!f->answer_ok);
    dap_evaluate_hover(s, S("g_total"), on_answer, f);
    WAIT_FOR(f, f->answers == 6);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("7"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(dap_disassembly) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(!dap_disassemble(s));
    CHECK(dap_break_toggle(s, PROGRAM, 2));
    start(f, "");
    WAIT_FOR(f, settled(f));
    CHECK(dap_can_disassemble(s));
    u64 serial = dap_disassembly_serial(s);
    CHECK(dap_disassemble(s));
    WAIT_FOR(f, dap_disassembly_serial(s) != serial);
    CHECK_EQ(dap_instruction_count(s), 64);
    u32 current = UINT32_MAX;
    for (u32 i = 0; i < dap_instruction_count(s); i++)
        if (dap_instruction(s, i).current) current = i;
    CHECK_EQ(current, 24);
    DapInstruction in = dap_instruction(s, 24);
    CHECK_STR(str_from_cstr(in.address), S("0x100c")); // line 3
    CHECK_STR(str_from_cstr(in.text), S("mov w0, #3"));
    CHECK_STR(str_from_cstr(in.bytes), S("0c 00 80 52"));
    CHECK_STR(str_from_cstr(dap_instruction(s, 0).symbol), S("main"));
    CHECK_STR(str_from_cstr(dap_instruction(s, 1).symbol), S(""));
    CHECK_STR(str_from_cstr(dap_instruction(s, 64).text), S(""));

    // Steps by instruction stay on the line; the instructions go with the place.
    dap_step_by_instruction(s, true);
    dap_step_over(s);
    CHECK_EQ(dap_instruction_count(s), 0);
    WAIT_FOR(f, settled(f));
    CHECK(said(f, "console:one instruction"));
    CHECK_EQ(dap_frame(s, 0).row, 2);
    dap_step_by_instruction(s, false);
    dap_step_over(s);
    WAIT_FOR(f, settled(f) && dap_frame(s, 0).row == 3);

    // Choosing a frame drops what was around the previous one.
    serial = dap_disassembly_serial(s);
    CHECK(dap_disassemble(s));
    WAIT_FOR(f, dap_disassembly_serial(s) != serial && dap_instruction_count(s) == 64);
    serial = dap_disassembly_serial(s);
    dap_select_frame(s, 0);
    CHECK_EQ(dap_instruction_count(s), 0);
    CHECK(dap_disassembly_serial(s) != serial);
    WAIT_FOR(f, settled(f));
    serial = dap_disassembly_serial(s);
    dap_select_frame(s, 0); // nothing to drop, and still to be asked again
    CHECK(dap_disassembly_serial(s) != serial);
    WAIT_FOR(f, settled(f));

    // So does the end of the run.
    serial = dap_disassembly_serial(s);
    CHECK(dap_disassemble(s));
    WAIT_FOR(f, dap_disassembly_serial(s) != serial && dap_instruction_count(s) == 64);
    serial = dap_disassembly_serial(s);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_EQ(dap_instruction_count(s), 0);
    CHECK(dap_disassembly_serial(s) != serial);
    teardown(f);
}

TEST(dap_child_sessions) {
    Fixture *f = setup();
    DapSession *s = f->s;
    CHECK(dap_watch_add(s, S("counter")));
    start(f, "\"fake\":\"child\"");
    WAIT_FOR(f, dap_session_count(s) == 2 && dap_session_focus(s) == 1 && settled(f));
    CHECK(said(f, "console:started the debug session worker process"));
    CHECK(said(f, "console:startDebugging: ok"));
    CHECK_STR(str_from_cstr(dap_session_name(s, 1)), S("worker process"));
    CHECK_EQ(dap_session_state(s, 0), DAP_STOPPED);
    CHECK_EQ(dap_session_state(s, 1), DAP_STOPPED);
    CHECK_EQ(dap_session_state(s, 2), DAP_OFF);
    CHECK_STR(str_from_cstr(dap_stop_reason(s)), S("entry"));
    CHECK_EQ(dap_watch_count(s), 1); // the child has the watches too

    // The parent comes back into view when chosen.
    u64 place = dap_place_serial(s);
    dap_session_select(s, 0);
    CHECK_EQ(dap_session_focus(s), 0);
    CHECK(dap_place_serial(s) != place);
    dap_session_select(s, 1);

    // The child runs to its end, and goes; the parent has the focus again.
    dap_continue(s);
    WAIT_FOR(f, dap_session_count(s) == 1);
    CHECK_EQ(dap_session_focus(s), 0);
    CHECK_EQ(dap_state(s), DAP_STOPPED);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);

    // Stopping the parent stops its children.
    f = setup();
    s = f->s;
    start(f, "\"fake\":\"child\"");
    WAIT_FOR(f, dap_session_count(s) == 2 && dap_session_state(s, 1) == DAP_STOPPED);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF && dap_session_count(s) == 1);
    teardown(f);
}

// A row past the end of an open file is its last line, as for a toggled breakpoint.
TEST(dap_breakpoint_settings_past_the_end_of_the_file) {
    DapSession *s = dap_new((DapHost){0});
    Buffer *buf = buf_new(1, S("one\ntwo\nthree"));
    dap_breaks_attach(s, "/tmp/past.c", buf);
    DapBreakSettings when = {S("x > 1"), S(""), S("")};
    CHECK(dap_break_set(s, "/tmp/past.c", 9, &when));
    DapBreakSettings got;
    CHECK(dap_break_settings(s, "/tmp/past.c", 2, &got));
    CHECK_STR(got.condition, S("x > 1"));
    dap_breaks_detach(s, "/tmp/past.c");
    buf_free(buf);
    dap_free(s);
}
