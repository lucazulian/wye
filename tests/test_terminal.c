#include "test.h"

#include "platform/os.h"
#include "platform/pty.h"
#include "platform/window.h"
#include "term/keys.h"
#include "term/term.h"
#include "workspace/tasks.h"

// Runs until the output holds `until`, or the program ends.
static bool run_until(Pty *p, Term *t, ByteBuf *all, const char *until) {
    for (int i = 0; i < 5000; i++) {
        usize before = all->len;
        bool open = pty_read(p, all);
        if (all->len > before) term_feed(t, all->items + before, all->len - before);
        if (until &&
            str_find((Str){(char *)all->items, all->len}, str_from_cstr(until)) != STR_NPOS)
            return true;
        if (!open) return false;
        if (all->len == before) os_sleep_ms(1);
    }
    return false;
}

TEST(pty_runs_a_program) {
    ByteBuf out = {0};
    Term *t = term_new(80, 24, 100, (TermCallbacks){0});
    char *argv[] = {"/bin/sh", "-c",
                    "stty size; echo $TERM $EXTRA; read line; echo got:$line; stty size; "
                    "printf '\\033[2J\\033[3;5Hhere'; exit 7",
                    NULL};
    char *env[] = {"EXTRA=more", NULL};
    Pty *p = pty_start(argv, "/tmp", env, 80, 24, NULL, NULL);
    CHECK(p != NULL);
    if (!p) return;
    CHECK(run_until(p, t, &out, "24 80"));
    CHECK(run_until(p, t, &out, "xterm-256color more"));
    pty_resize(p, 100, 30);
    pty_write(p, "h\xC3\xA9llo\n", 7);
    CHECK(run_until(p, t, &out, "got:h\xC3\xA9llo"));
    CHECK(run_until(p, t, &out, "30 100"));
    CHECK(!run_until(p, t, &out, NULL));
    CHECK_EQ(pty_exit_code(p), 7);
    CHECK_EQ(term_row(t, 2)[4].cp, 'h');
    pty_free(p);
    // One that ignores the hangup is ended all the same.
    char *stubborn[] = {"/bin/sh", "-c", "trap '' HUP; echo up; while :; do sleep 1; done", NULL};
    array_clear(&out);
    p = pty_start(stubborn, NULL, NULL, 80, 24, NULL, NULL);
    CHECK(p && run_until(p, t, &out, "up"));
    u64 start = os_now_ns();
    pty_free(p);
    CHECK(os_now_ns() - start < 3000000000ull);
    char *missing[] = {"/no/such/program", NULL};
    CHECK(pty_start(missing, NULL, NULL, 80, 24, NULL, NULL) == NULL);
    term_free(t);
    array_free(&out);
}

TEST(terminal_keys) {
    char b[32];
#define KEY(k, m, app, want) CHECK_STR(((Str){b, term_encode_key(k, m, app, b)}), S(want))
    KEY('c', MOD_CTRL, false, "\x03");
    KEY(KEY_UP, 0, false, "\x1b[A");
    KEY(KEY_UP, 0, true, "\x1bOA");
    KEY(KEY_LEFT, MOD_ALT, false,
        "\x1b"
        "b");
    KEY(KEY_RIGHT, MOD_CTRL | MOD_SHIFT, true, "\x1b[1;6C");
    KEY(KEY_TAB, MOD_SHIFT, false, "\x1b[Z");
    KEY(KEY_BACKSPACE, 0, false, "\x7f");
    KEY(KEY_ENTER, 0, false, "\r");
    KEY(KEY_F5, 0, false, "\x1b[15~");
    KEY(KEY_F1, 0, false, "\x1bOP");
    KEY(KEY_DELETE, 0, false, "\x1b[3~");
    KEY('[', MOD_CTRL, false, "\x1b");
    KEY('a', 0, false, ""); // arrives as text
#undef KEY
    CHECK_STR(((Str){b, term_encode_mouse(0, true, 0, 9, 4, true, b)}), S("\x1b[<0;10;5M"));
    CHECK_STR(((Str){b, term_encode_mouse(0, false, 0, 9, 4, true, b)}), S("\x1b[<0;10;5m"));
    CHECK_STR(((Str){b, term_encode_mouse(64, true, 0, 0, 0, false, b)}), S("\x1b[M`!!"));
}

TEST(tasks_from_json) {
    Arena *a = arena_new(0);
    Tasks t = {0};
    Str error = {0};
    CHECK(tasks_load(
        &t,
        S("[ {\"label\": \"test\", \"command\": \"make\", \"args\": [\"test\", \"it's a b\"],"
          " \"env\": {\"X\": \"1\"}}, // note\n {\"command\": \"ls -l | wc\"}, {} ]"),
        true, a, &error));
    CHECK_EQ(t.len, 2);
    CHECK_STR(t.items[0].command, S("make test 'it'\\''s a b'"));
    CHECK_STR(t.items[0].env.items[0], S("X=1"));
    CHECK_STR(t.items[1].label, S("ls -l | wc"));
    CHECK(!tasks_load(&t, S("{}"), true, a, &error) && error.len);
    tasks_free(&t);
    arena_free(a);
}
