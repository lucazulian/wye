// Remote projects (collab/remote.h): targets, the command lines given to ssh and docker, and
// a folder opened, edited and saved through tests/fake_remote standing in for both, with the
// real wye-host at the far end.
#include "test.h"

#include "collab/remote.h"
#include "workspace/python_env.h"
#include "collab/session.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

TEST(remote_parse_targets) {
    RemoteTarget t;
    const char *why;
    CHECK(remote_parse(S("ssh://ada@build.example.org:2222/srv/app"), &t, &why));
    CHECK_EQ(t.kind, REMOTE_SSH);
    CHECK_STR(str_from_cstr(t.user), S("ada"));
    CHECK_STR(str_from_cstr(t.host), S("build.example.org"));
    CHECK_EQ(t.port, 2222);
    CHECK_STR(str_from_cstr(t.path), S("/srv/app"));
    CHECK(remote_parse(S("ssh://devbox/~/code/wye"), &t, &why));
    CHECK(!t.user[0] && !t.port);
    CHECK_STR(str_from_cstr(t.path), S("~/code/wye"));
    CHECK(remote_parse(S("ssh://devbox"), &t, &why));
    CHECK_STR(str_from_cstr(t.path), S("."));
    CHECK(remote_parse(S("ssh://devbox/"), &t, &why));
    CHECK_STR(str_from_cstr(t.path), S("/"));
    CHECK(remote_parse(S("me@devbox:project dir/a"), &t, &why));
    CHECK_EQ(t.kind, REMOTE_SSH);
    CHECK_STR(str_from_cstr(t.user), S("me"));
    CHECK_STR(str_from_cstr(t.path), S("project dir/a"));
    CHECK(remote_parse(S("devbox:"), &t, &why));
    CHECK_STR(str_from_cstr(t.path), S("."));
    CHECK(remote_parse(S("docker://web-1/app"), &t, &why));
    CHECK_EQ(t.kind, REMOTE_DOCKER);
    CHECK_STR(str_from_cstr(t.host), S("web-1"));
    CHECK_STR(str_from_cstr(t.path), S("/app"));
    CHECK(remote_parse(S("docker://3f2a9c"), &t, &why));
    CHECK_STR(str_from_cstr(t.path), S("."));
    CHECK(!remote_parse(S("ssh://*h/"), &t, &why)); // the first character is checked too
    CHECK(remote_parse(S("a@h:x"), &t, &why));
    CHECK_STR(str_from_cstr(t.user), S("a"));
    CHECK(remote_parse(S("ssh://h:65535/x\x80y"), &t, &why)); // UTF-8 is not a control character
    CHECK_EQ(t.port, 65535);
    // The folder fits in its field, or is refused.
    char long_path[1100];
    memset(long_path, 'a', sizeof long_path);
    long_path[0] = 'h';
    long_path[1] = ':';
    CHECK(!remote_parse((Str){long_path, 2 + 1024}, &t, &why));
    CHECK(remote_parse((Str){long_path, 2 + 1023}, &t, &why));
    CHECK_EQ(strlen(t.path), 1023);
    // What ssh or docker would read as an option, or what is not a target at all.
    static const char *const bad[] = {"ssh://-oProxyCommand=x/",
                                      "-oProxyCommand=x:/tmp",
                                      "ssh://a@-b/",
                                      "ssh://-a@b/",
                                      "docker://-it/",
                                      "ssh://host:0/",
                                      "ssh://host:99999/",
                                      "ssh://host:2x/",
                                      "ssh:///path",
                                      "devbox",
                                      "http://devbox/",
                                      "",
                                      "docker://",
                                      "ssh://h/a\nb",
                                      "h:a\tb",
                                      "ssh://h o/",
                                      "ssh://a b@h/",
                                      "h:\tx",
                                      "h:a\x1f"
                                      "b",
                                      "h:a\x7f"
                                      "b",
                                      "ssh://host:65536/"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        why = NULL;
        bool ok = remote_parse(str_from_cstr(bad[i]), &t, &why);
        CHECK(!ok && why);
        if (ok) fprintf(stderr, "accepted: %s\n", bad[i]);
    }
}

TEST(remote_format_and_label) {
    RemoteTarget t;
    const char *why;
    char out[1200];
    static const char *const same[] = {
        "ssh://ada@h:2222/srv/app", "ssh://h/~/code", "ssh://h", "ssh://h/",
        "docker://web/app",         "docker://web"};
    for (usize i = 0; i < ARRAY_LEN(same); i++) {
        CHECK(remote_parse(str_from_cstr(same[i]), &t, &why));
        remote_format(&t, out, sizeof out);
        CHECK_STR(str_from_cstr(out), str_from_cstr(same[i]));
    }
    CHECK(remote_parse(S("me@h:rel/dir"), &t, &why));
    remote_format(&t, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("ssh://me@h/~/rel/dir"));
    remote_label(&t, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("h:rel/dir"));
    CHECK(remote_parse(S("ssh://h"), &t, &why));
    remote_label(&t, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("h:~"));
    CHECK(remote_parse(S("docker://web"), &t, &why));
    remote_label(&t, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("web"));
}

TEST(remote_shell_quote) {
    Arena *a = arena_new(0);
    CHECK_STR(remote_shell_quote(a, S("plain")), S("'plain'"));
    CHECK_STR(remote_shell_quote(a, S("it's")), S("'it'\\''s'"));
    CHECK_STR(remote_shell_quote(a, S("~/a b")), S("~/'a b'"));
    CHECK_STR(remote_shell_quote(a, S("~")), S("~"));
    CHECK_STR(remote_shell_quote(a, S("~user")), S("'~user'"));
    CHECK_STR(remote_shell_quote(a, S("$(rm -rf /)")), S("'$(rm -rf /)'"));
    CHECK_STR(remote_shell_quote(a, S("")), S("''"));
    arena_free(a);
}

static Str joined(Arena *a, char **argv) {
    Str out = S("");
    for (u32 i = 0; argv[i]; i++)
        out = str_fmt(a, "%.*s%s[%s]", STR_ARG(out), i ? " " : "", argv[i]);
    return out;
}

TEST(remote_command_lines) {
    Arena *a = arena_new(0);
    RemoteTarget t;
    const char *why;
    RemoteConfig c = {
        .ssh = "ssh", .docker = "docker", .host_command = "~/bin/wye-host", .servers = true};
    CHECK(remote_parse(S("ssh://ada@h:2222/~/my project"), &t, &why));
    CHECK_STR(joined(a, remote_host_argv(a, &t, &c)),
              S("[ssh] [-T] [-o] [BatchMode=yes] [-o] [ServerAliveInterval=15] [-p] [2222] [-l] "
                "[ada] [--] [h] [exec ~/'bin/wye-host' --stdio ~/'my project']"));
    c.servers = false;
    CHECK(remote_parse(S("h:-odd"), &t, &why));
    CHECK_STR(joined(a, remote_host_argv(a, &t, &c)),
              S("[ssh] [-T] [-o] [BatchMode=yes] [-o] [ServerAliveInterval=15] [--] [h] "
                "[exec ~/'bin/wye-host' --stdio --no-servers './-odd']"));
    CHECK(remote_parse(S("ssh://h/srv/app"), &t, &why));
    CHECK_STR(joined(a, remote_shell_argv(a, &t, &c, S(""))),
              S("[ssh] [-t] [-o] [ServerAliveInterval=15] [--] [h] "
                "[cd '/srv/app' && exec \"${SHELL:-sh}\" -l]"));
    CHECK(remote_parse(S("u@h:x"), &t, &why));
    CHECK(strstr(joined(a, remote_shell_argv(a, &t, &c, S(""))).ptr, "[-l] [u]") != NULL);
    CHECK(remote_parse(S("ssh://h/srv/app"), &t, &why));
    CHECK_STR(joined(a, remote_shell_argv(a, &t, &c, S("make test"))),
              S("[ssh] [-t] [-o] [ServerAliveInterval=15] [--] [h] "
                "[cd '/srv/app' && exec \"${SHELL:-sh}\" -lc 'make test']"));
    CHECK(remote_parse(S("docker://web/app"), &t, &why));
    c.host_command = "";
    CHECK_STR(joined(a, remote_host_argv(a, &t, &c)),
              S("[docker] [exec] [-i] [web] [wye-host] [--stdio] [--no-servers] [/app]"));
    CHECK_STR(joined(a, remote_shell_argv(a, &t, &c, S(""))),
              S("[docker] [exec] [-it] [web] [sh] [-c] [cd '/app' && exec \"${SHELL:-sh}\" -l]"));
    CHECK(remote_parse(S("docker://web"), &t, &why));
    CHECK_STR(joined(a, remote_shell_argv(a, &t, &c, S(""))),
              S("[docker] [exec] [-it] [web] [sh] [-c] [exec \"${SHELL:-sh}\" -l]"));
    // The question about the folder's Python: no terminal, nothing to type into.
    c.host_command = "~/bin/wye-host";
    CHECK(remote_parse(S("ssh://h/srv/my app"), &t, &why));
    CHECK_STR(joined(a, remote_python_argv(a, &t, &c, false, NULL)),
              S("[ssh] [-T] [-o] [BatchMode=yes] [-o] [ServerAliveInterval=15] [--] [h] "
                "[exec ~/'bin/wye-host' --python-env '/srv/my app']"));
    CHECK_STR(joined(a, remote_python_argv(a, &t, &c, true, "")),
              S("[ssh] [-T] [-o] [BatchMode=yes] [-o] [ServerAliveInterval=15] [--] [h] "
                "[exec ~/'bin/wye-host' --python-env --trusted '/srv/my app']"));
    CHECK_STR(joined(a, remote_python_argv(a, &t, &c, true, "it's/python")),
              S("[ssh] [-T] [-o] [BatchMode=yes] [-o] [ServerAliveInterval=15] [--] [h] "
                "[exec ~/'bin/wye-host' --python-env --trusted --interpreter 'it'\\''s/python' "
                "'/srv/my app']"));
    CHECK(remote_parse(S("docker://web/app"), &t, &why));
    CHECK_STR(joined(a, remote_python_argv(a, &t, &c, false, NULL)),
              S("[docker] [exec] [web] [~/bin/wye-host] [--python-env] [/app]"));
    c.host_command = "";
    CHECK_STR(joined(a, remote_python_argv(a, &t, &c, true, ".venv")),
              S("[docker] [exec] [web] [wye-host] [--python-env] [--trusted] [--interpreter] "
                "[.venv] [/app]"));
    // Empty programs are the usual ones.
    c.docker = "";
    c.ssh = "";
    CHECK_STR(str_from_cstr(remote_python_argv(a, &t, &c, true, NULL)[0]), S("docker"));
    CHECK_STR(str_from_cstr(remote_shell_argv(a, &t, &c, S(""))[0]), S("docker"));
    CHECK_STR(str_from_cstr(remote_host_argv(a, &t, &c)[0]), S("docker"));
    CHECK(remote_parse(S("ssh://h/x"), &t, &why));
    CHECK_STR(str_from_cstr(remote_shell_argv(a, &t, &c, S(""))[0]), S("ssh"));
    CHECK_STR(str_from_cstr(remote_host_argv(a, &t, &c)[0]), S("ssh"));
    CHECK_STR(str_from_cstr(remote_python_argv(a, &t, &c, true, NULL)[0]), S("ssh"));
    arena_free(a);
}

// The far side says which Python its folder uses: the real wye-host, behind the scripted ssh
// and docker.
TEST(remote_python_env_is_asked_of_the_far_side) {
    Arena *a = arena_new(0);
    char dir[] = "/tmp/wye-remote-python-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char real[1024];
    CHECK(realpath(dir, real) != NULL);
    mkdir(str_cstr(a, str_fmt(a, "%s/.venv", real)), 0755);
    mkdir(str_cstr(a, str_fmt(a, "%s/.venv/bin", real)), 0755);
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/.venv/bin/python", real)), S("#!/bin/sh\n")));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/.venv/pyvenv.cfg", real)),
                        S("home = /usr/bin\nversion = 3.12.4\n")));
    // The far side is this machine: an environment activated here is not the folder's.
    const char *was = getenv("VIRTUAL_ENV");
    char *saved = was ? strdup(was) : NULL;
    unsetenv("VIRTUAL_ENV");
    RemoteConfig c = {
        .ssh = WYE_FAKE_REMOTE, .docker = WYE_FAKE_REMOTE, .host_command = WYE_HOST_BIN};
    const char *forms[] = {"ssh://far%s", "docker://box%s"};
    for (int i = 0; i < 2; i++) {
        RemoteTarget t;
        const char *why;
        CHECK(remote_parse(str_fmt(a, forms[i], real), &t, &why));
        Str out;
        PythonEnv e;
        CHECK(python_run_process(NULL, remote_python_argv(a, &t, &c, true, NULL), a, &out));
        CHECK(python_env_read(str_trim(out), &e));
        CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
        CHECK_STR(str_from_cstr(e.python), str_fmt(a, "%s/.venv/bin/python", real));
        CHECK_STR(str_from_cstr(e.version), S("3.12.4"));
        CHECK_STR(str_from_cstr(e.name), S(".venv"));
        // Untrusted, the folder's own is held.
        CHECK(python_run_process(NULL, remote_python_argv(a, &t, &c, false, NULL), a, &out));
        CHECK(python_env_read(str_trim(out), &e));
        CHECK_EQ(e.source, PYTHON_FROM_PATH);
        CHECK_STR(str_from_cstr(e.held), S(".venv"));
        // The person's choice goes along.
        CHECK(python_run_process(NULL, remote_python_argv(a, &t, &c, true, "nowhere"), a, &out));
        CHECK(python_env_read(str_trim(out), &e));
        CHECK(e.bad_setting);
    }
    // A folder that is not there is an error, not an answer.
    RemoteTarget t;
    const char *why;
    Str out;
    CHECK(remote_parse(S("ssh://far/nowhere/at/all"), &t, &why));
    CHECK(!python_run_process(NULL, remote_python_argv(a, &t, &c, true, NULL), a, &out));
    if (saved) setenv("VIRTUAL_ENV", saved, 1);
    free(saved);
    char *rm[] = {"rm", "-rf", dir, NULL};
    char o[16], err[64];
    usize len;
    process_capture(rm, o, sizeof o, &len, err, sizeof err, 5000);
    arena_free(a);
}

TEST(remote_reads_the_invitation_line) {
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    Invitation inv = {0}, got;
    snprintf(inv.host, sizeof inv.host, "127.0.0.1");
    inv.port = 4747;
    for (int i = 0; i < NET_ROOM_LEN; i++) inv.room[i] = (u8)i;
    for (int i = 0; i < NET_SECRET_LEN; i++) inv.secret[i] = (u8)(200 - i);
    char line[INVITATION_MAX + 8];
    invitation_format(&inv, line, INVITATION_MAX);
    strcat(line, "\nAFTER");
    CHECK(write(sv[0], line, strlen(line)) == (ssize_t)strlen(line));
    CHECK(remote_read_invitation(sv[1], &got));
    CHECK(!memcmp(got.room, inv.room, NET_ROOM_LEN) && !memcmp(got.secret, inv.secret, 32));
    char rest[8] = {0};
    CHECK_EQ(read(sv[1], rest, 5), 5); // nothing after the line was taken
    CHECK_STR(str_from_cstr(rest), S("AFTER"));
    // A line longer than any invitation is refused, without writing past the buffer.
    char longer[INVITATION_MAX + 10];
    memset(longer, 'a', sizeof longer);
    longer[sizeof longer - 1] = '\n';
    CHECK(write(sv[0], longer, sizeof longer) == (ssize_t)sizeof longer);
    CHECK(!remote_read_invitation(sv[1], &got)); // it stops at the 402nd byte
    char drain[16];
    CHECK(read(sv[1], drain, sizeof drain) == (ssize_t)(sizeof longer - INVITATION_MAX - 2));
    // Not an invitation, and a stream that ends first.
    CHECK(write(sv[0], "hello\n", 6) == 6);
    CHECK(!remote_read_invitation(sv[1], &got));
    close(sv[0]);
    CHECK(!remote_read_invitation(sv[1], &got));
    close(sv[1]);
}

// --- a folder over the transport -------------------------------------------------------------

typedef struct Guest {
    Session *s;
    Buffer *buf;
    u32 opened, saved, failed;
    char message[200];
} Guest;

static void guest_poll(Guest *g) {
    session_poll(g->s);
    SessionEvent ev;
    while (session_next_event(g->s, &ev)) {
        if (ev.kind == SEV_OPENED) {
            g->buf = ev.buf;
            g->opened++;
        } else if (ev.kind == SEV_SAVED) {
            g->saved += ev.ok;
            g->failed += !ev.ok;
        } else if (ev.kind == SEV_OPEN_FAILED) {
            g->failed++;
            snprintf(g->message, sizeof g->message, "%.*s", STR_ARG(ev.message));
        }
    }
}

#define WAIT_UNTIL(link, g, cond)                                                                  \
    do {                                                                                           \
        u64 until_ = os_now_ns() + 30000000000ull;                                                 \
        while (!(cond) && os_now_ns() < until_) {                                                  \
            if ((g)->s) guest_poll(g);                                                             \
            os_sleep_ms(2);                                                                        \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

static void open_edit_save(const char *target, const char *dir) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char log[256];
    snprintf(log, sizeof log, "%s/transport.log", dir);
    RemoteTarget t;
    const char *why;
    CHECK(remote_parse(str_from_cstr(target), &t, &why));
    RemoteConfig c = {.ssh = WYE_FAKE_REMOTE,
                      .docker = WYE_FAKE_REMOTE,
                      .host_command = WYE_HOST_BIN,
                      .servers = false};
    Invitation inv;
    char error[200];
    RemoteLink *link = remote_start(&t, &c, log, &inv, error, sizeof error);
    CHECK(link != NULL);
    if (!link) {
        fprintf(stderr, "remote_start: %s\n", error);
        scratch_end(scratch);
        return;
    }
    char why_ended[300] = "";
    Guest g = {0};
    WAIT_UNTIL(link, &g, remote_poll(link, why_ended, sizeof why_ended) != REMOTE_STARTING);
    CHECK_EQ(remote_poll(link, why_ended, sizeof why_ended), REMOTE_READY);
    if (why_ended[0]) fprintf(stderr, "remote: %s\n", why_ended);
    g.s = session_new(&(SessionConfig){.invitation = inv, .name = "guest"});
    session_debug_fast_retry(g.s);
    WAIT_UNTIL(link, &g, session_state(g.s) == SESSION_ONLINE);
    const SessionFile *files;
    WAIT_UNTIL(link, &g, session_files(g.s, &files, NULL) >= 2);
    bool has_a = false, has_dir = false;
    u32 n = session_files(g.s, &files, NULL);
    for (u32 i = 0; i < n; i++) {
        has_a |= str_eq(files[i].path, S("a.txt")) && !files[i].is_dir;
        has_dir |= str_eq(files[i].path, S("sub")) && files[i].is_dir;
    }
    CHECK(has_a && has_dir);
    session_open(g.s, S("a.txt"));
    WAIT_UNTIL(link, &g, g.opened == 1 || g.failed);
    CHECK(g.buf != NULL);
    if (g.buf) {
        CHECK_STR(rope_to_str(buf_text(g.buf), a), S("far away\n"));
        buf_edit(g.buf, 0, 0, S("edited "));
        session_save(g.s, g.buf);
        WAIT_UNTIL(link, &g, g.saved == 1 || g.failed);
        Str disk;
        CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%s/a.txt", dir)), &disk));
        CHECK_STR(disk, S("edited far away\n"));
        session_close(g.s, g.buf);
    }
    // Closing the project ends the far side too.
    session_free(g.s);
    remote_stop(link);
    if (g.buf) buf_free(g.buf);
    scratch_end(scratch);
}

static void make_folder(char *dir) {
    CHECK(test_temp_dir(dir) != NULL);
    char path[256];
    snprintf(path, sizeof path, "%s/a.txt", dir);
    CHECK(os_write_file(path, S("far away\n")));
    snprintf(path, sizeof path, "%s/sub", dir);
    CHECK(os_make_dir(path));
    snprintf(path, sizeof path, "%s/sub/b.txt", dir);
    CHECK(os_write_file(path, S("b\n")));
}

TEST(remote_opens_a_folder_over_ssh) {
    char dir[] = "/tmp/wye-remote-XXXXXX";
    make_folder(dir);
    char target[300];
    snprintf(target, sizeof target, "ssh://tester@localhost:2222%s", dir);
    open_edit_save(target, dir);
}

TEST(remote_opens_a_folder_in_a_container) {
    char dir[] = "/tmp/wye-remote-XXXXXX";
    make_folder(dir);
    char target[300];
    snprintf(target, sizeof target, "docker://box%s", dir);
    open_edit_save(target, dir);
}

TEST(remote_says_why_it_could_not_connect) {
    char dir[] = "/tmp/wye-remote-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char log[256];
    snprintf(log, sizeof log, "%s/transport.log", dir);
    RemoteTarget t;
    const char *why;
    RemoteConfig c = {
        .ssh = WYE_FAKE_REMOTE, .docker = WYE_FAKE_REMOTE, .host_command = WYE_HOST_BIN};
    static const char *const targets[] = {"ssh://unreachable/x", "docker://unreachable/x",
                                          "ssh://h/no/such/folder/here"};
    static const char *const expect[] = {"Connection refused", "No such container", "cannot read"};
    for (usize i = 0; i < ARRAY_LEN(targets); i++) {
        CHECK(remote_parse(str_from_cstr(targets[i]), &t, &why));
        Invitation inv;
        char error[200], ended[300] = "";
        RemoteLink *link = remote_start(&t, &c, log, &inv, error, sizeof error);
        CHECK(link != NULL);
        if (!link) continue;
        // A room and a secret of their own, on this machine's loopback.
        static u8 last_secret[NET_SECRET_LEN];
        u8 zero[NET_SECRET_LEN] = {0};
        CHECK(memcmp(inv.secret, zero, sizeof zero) != 0);
        CHECK(memcmp(inv.secret, last_secret, sizeof zero) != 0);
        memcpy(last_secret, inv.secret, sizeof zero);
        CHECK_STR(str_from_cstr(inv.host), S("127.0.0.1"));
        CHECK(inv.port != 0);
        u64 until = os_now_ns() + 20000000000ull;
        RemoteState s;
        while ((s = remote_poll(link, ended, sizeof ended)) == REMOTE_STARTING &&
               os_now_ns() < until)
            os_sleep_ms(2);
        CHECK_EQ(s, REMOTE_ENDED);
        CHECK(strstr(ended, expect[i]) != NULL);
        if (!strstr(ended, expect[i])) fprintf(stderr, "%s: %s\n", targets[i], ended);
        remote_stop(link);
    }
    // A program that is not there.
    c.ssh = "/nonexistent/ssh";
    CHECK(remote_parse(S("ssh://h/x"), &t, &why));
    Invitation inv;
    char error[200];
    CHECK(remote_start(&t, &c, log, &inv, error, sizeof error) == NULL);
    CHECK(strstr(error, "/nonexistent/ssh") != NULL);
}

// Runs the transport to its end and gives the reason it ended.
static void ended_reason(const RemoteTarget *t, const RemoteConfig *c, const char *log, char *ended,
                         usize cap) {
    Invitation inv;
    char error[200];
    ended[0] = 0;
    RemoteLink *link = remote_start(t, c, log, &inv, error, sizeof error);
    CHECK(link != NULL);
    if (!link) return;
    u64 until = os_now_ns() + 20000000000ull;
    while (remote_poll(link, ended, cap) == REMOTE_STARTING && os_now_ns() < until) os_sleep_ms(2);
    remote_stop(link);
}

// The reason given is the transport's last line of errors, as it wrote it.
TEST(remote_gives_the_last_line_of_errors) {
    char dir[] = "/tmp/wye-remote-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char log[256], script[256], ended[300];
    snprintf(script, sizeof script, "%s/host.sh", dir);
    CHECK(os_write_file(script, S("#!/bin/sh\necho first >&2\necho >&2\necho '  middle  ' >&2\n"
                                  "printf '  last line  ' >&2\nexit 3\n")));
    chmod(script, 0700);
    RemoteTarget t;
    const char *why;
    RemoteConfig c = {.ssh = WYE_FAKE_REMOTE, .docker = WYE_FAKE_REMOTE, .host_command = script};
    static const char *const cases[][2] = {
        {"ssh://h/x", "last line"},
        {"ssh://unreachable/x", "ssh: connect to host unreachable port 22: Connection refused"}};
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        CHECK(remote_parse(str_from_cstr(cases[i][0]), &t, &why));
        snprintf(log, sizeof log, "%s/transport-%zu.log", dir, i);
        ended_reason(&t, &c, log, ended, sizeof ended);
        CHECK_STR(str_from_cstr(ended), str_from_cstr(cases[i][1]));
    }
    // Nothing written: the exit status says what happened.
    char reason[300];
    remote_reason(S(""), 5, reason, sizeof reason);
    CHECK_STR(str_from_cstr(reason), S("the connection ended (exit status 5)"));
    remote_reason(S("\n  \n\t\n"), -1, reason, sizeof reason);
    CHECK_STR(str_from_cstr(reason), S("the connection ended (exit status -1)"));
    remote_reason(S("a\nb\n"), 1, reason, sizeof reason);
    CHECK_STR(str_from_cstr(reason), S("b"));
    remote_reason(S("only"), 1, reason, 3);
    CHECK_STR(str_from_cstr(reason), S("on"));
}
