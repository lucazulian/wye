#include "test.h"
#include "base/arena.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "telemetry/telemetry.h"

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const TelSeries *find_series(const TelSnapshot *snap, TelGroup g, const char *name) {
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == g && !strcmp(snap->series[i].name, name))
            return &snap->series[i];
    return NULL;
}

static bool near(f64 value, f64 expected, f64 ratio) {
    return value >= expected / ratio && value <= expected * ratio;
}

TEST(telemetry_off_records_nothing) {
    tel_reset();
    tel_configure(false, false);
    CHECK_EQ(tel_now(), 0);
    tel_record_ms(TEL_LSP, "clangd completion", 5);
    tel_count(TEL_PREDICT, "accepted", 1);
    tel_event(TEL_WARN, TEL_LSP, "clangd stopped");
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    CHECK_EQ(snap->series_count, 0);
    CHECK_EQ(snap->event_count, 0);
    scratch_end(scratch);
}

TEST(telemetry_latency_percentiles) {
    tel_reset();
    tel_configure(true, false);
    CHECK(tel_now() != 0);
    for (int i = 1; i <= 100; i++) tel_record_ms(TEL_LSP, "clangd completion", i);
    tel_record_since(TEL_LSP, "ignored", 0); // no start: nothing
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    CHECK_EQ(snap->series_count, 1);
    const TelSeries *s = find_series(snap, TEL_LSP, "clangd completion");
    CHECK(s != NULL);
    if (s) {
        CHECK_EQ(s->kind, TEL_LATENCY);
        CHECK_EQ(s->count, 100);
        CHECK(s->min == 1 && s->max == 100 && s->last == 100 && s->sum == 5050);
        // Within a bucket, each 25% wider than the one before.
        CHECK(near(tel_percentile(s, 0.5), 50, 1.25));
        CHECK(near(tel_percentile(s, 0.95), 95, 1.25));
        CHECK(tel_percentile(s, 1) <= 100);
        CHECK(tel_percentile(s, 0) >= 1);
    }
    CHECK_EQ(tel_bucket(0), 0);
    CHECK_EQ(tel_bucket(-3), 0);
    CHECK_EQ(tel_bucket(NAN), 0);
    CHECK_EQ(tel_bucket(1e12), TEL_BUCKETS - 1);
    CHECK(tel_bucket(1) < tel_bucket(2));
    scratch_end(scratch);
    tel_configure(false, false);
}

TEST(telemetry_counters_gauges_and_recent) {
    tel_reset();
    tel_configure(true, false);
    tel_count(TEL_PREDICT, "accepted", 1);
    tel_count(TEL_PREDICT, "accepted", 2);
    for (int i = 0; i < 200; i++) tel_gauge(TEL_SYSTEM, "documents", i);
    // A name used with another kind keeps the first.
    tel_record_ms(TEL_PREDICT, "accepted", 7);
    char long_name[200];
    memset(long_name, 'x', sizeof long_name - 4);
    memcpy(long_name + sizeof long_name - 4, "\xc3\xa9", 3); // é, past the limit
    tel_count(TEL_APP, long_name, 1);
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    const TelSeries *c = find_series(snap, TEL_PREDICT, "accepted");
    CHECK(c && c->kind == TEL_COUNTER && c->sum == 3 && c->count == 2);
    const TelSeries *g = find_series(snap, TEL_SYSTEM, "documents");
    CHECK(g && g->kind == TEL_GAUGE && g->count == 200 && g->last == 199);
    if (g) {
        CHECK_EQ(g->recent_count, TEL_RECENT);
        CHECK(g->recent[0] == 200 - TEL_RECENT); // oldest first
        CHECK(g->recent[TEL_RECENT - 1] == 199);
    }
    bool found_long = false;
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == TEL_APP) {
            found_long = true;
            CHECK_EQ(strlen(snap->series[i].name), TEL_NAME_MAX - 1);
            CHECK(utf8_valid(str_from_cstr(snap->series[i].name)));
        }
    CHECK(found_long);
    // Sorted by group, then name.
    for (u32 i = 1; i < snap->series_count; i++)
        CHECK(snap->series[i - 1].group < snap->series[i].group ||
              (snap->series[i - 1].group == snap->series[i].group &&
               strcmp(snap->series[i - 1].name, snap->series[i].name) < 0));
    scratch_end(scratch);
    tel_configure(false, false);
}

TEST(telemetry_events_ring) {
    tel_reset();
    tel_configure(false, true);
    for (int i = 0; i < TEL_MAX_EVENTS + 10; i++) tel_event(TEL_INFO, TEL_APP, "event %d", i);
    // A long text of two-byte characters is cut on a character boundary.
    char text[400] = "";
    for (int i = 0; i < 150; i++) strcat(text, "\xc3\xa9");
    tel_event(TEL_ERROR, TEL_LSP, "%s", text);
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    CHECK_EQ(snap->event_count, TEL_MAX_EVENTS);
    CHECK_EQ(snap->events_dropped, 11);
    CHECK(!strcmp(snap->events[0].text, "event 11"));
    const TelEvent *last = &snap->events[snap->event_count - 1];
    CHECK_EQ(last->level, TEL_ERROR);
    CHECK(utf8_valid(str_from_cstr(last->text)));
    CHECK(strlen(last->text) >= TEL_EVENT_MAX - 2);
    CHECK(last->uptime >= snap->events[0].uptime);
    scratch_end(scratch);
    tel_configure(false, false);
}

TEST(telemetry_snapshot_round_trip) {
    tel_reset();
    tel_configure(true, true);
    for (int i = 1; i <= 30; i++) tel_record_ms(TEL_SYNTAX, "parse c", i * 0.5);
    tel_count(TEL_COLLAB, "reconnects", 4);
    tel_gauge(TEL_SYSTEM, "pool queue", 3);
    tel_event(TEL_WARN, TEL_LSP, "clangd \"stopped\"\nrestarting");
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *a = tel_snapshot(scratch.arena);
    Str json = tel_snapshot_encode(scratch.arena, a);
    Str err = {0};
    TelSnapshot *b = tel_snapshot_decode(scratch.arena, json, &err);
    CHECK(b != NULL);
    if (b) {
        CHECK_EQ(b->series_count, a->series_count);
        CHECK_EQ(b->event_count, a->event_count);
        CHECK_EQ(b->started, a->started);
        CHECK(b->metrics && b->diagnostics);
        for (u32 i = 0; i < a->series_count && i < b->series_count; i++) {
            const TelSeries *x = &a->series[i], *y = &b->series[i];
            CHECK(x->group == y->group && x->kind == y->kind && !strcmp(x->name, y->name));
            CHECK(x->count == y->count && x->sum == y->sum && x->min == y->min &&
                  x->max == y->max && x->last == y->last);
            CHECK(!memcmp(x->buckets, y->buckets, sizeof x->buckets));
            CHECK_EQ(x->recent_count, y->recent_count);
            CHECK(!memcmp(x->recent, y->recent, x->recent_count * sizeof(f32)));
        }
        if (b->event_count)
            CHECK(!strcmp(b->events[0].text, a->events[0].text) &&
                  b->events[0].level == TEL_WARN && b->events[0].group == TEL_LSP);
        // Encoding it again gives the same text.
        CHECK_STR(tel_snapshot_encode(scratch.arena, b), json);
    }
    scratch_end(scratch);
    tel_configure(false, false);
}

TEST(telemetry_decode_hostile) {
    ArenaMark scratch = scratch_begin(NULL);
    Str err = {0};
    CHECK(!tel_snapshot_decode(scratch.arena, S("not json"), &err) && err.len);
    CHECK(!tel_snapshot_decode(scratch.arena, S("[]"), &err));
    CHECK(!tel_snapshot_decode(scratch.arena, S("{\"format\":\"other\",\"version\":1}"), &err));
    CHECK(!tel_snapshot_decode(scratch.arena, S("{\"format\":\"wye-telemetry\",\"version\":2}"),
                               &err));
    // Unknown groups are skipped, numbers clamped, arrays cut to their limits.
    Str json = S("{\"format\":\"wye-telemetry\",\"version\":1,\"series\":["
                 "{\"group\":\"nope\",\"kind\":\"latency\",\"name\":\"x\"},"
                 "{\"group\":\"lsp\",\"kind\":\"latency\",\"name\":\"y\",\"count\":-5,"
                 "\"min\":9,\"max\":1,\"sum\":1e300,"
                 "\"buckets\":[1,2,-3,1e20,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,"
                 "24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,"
                 "50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66],"
                 "\"recent\":[\"a\",1e99,2]},"
                 "7],\"events\":[{\"level\":\"loud\",\"text\":3}, 1]}");
    TelSnapshot *s = tel_snapshot_decode(scratch.arena, json, &err);
    CHECK(s != NULL);
    if (s) {
        CHECK_EQ(s->series_count, 1);
        CHECK_EQ(s->series[0].count, 0);
        CHECK(s->series[0].min <= s->series[0].max);
        CHECK_EQ(s->series[0].buckets[2], 0);
        CHECK_EQ(s->series[0].buckets[3], UINT32_MAX);
        CHECK_EQ(s->series[0].recent_count, 3);
        CHECK(s->series[0].recent[1] == 1e30f);
        CHECK_EQ(s->event_count, 1);
        CHECK_EQ(s->events[0].level, TEL_INFO);
        CHECK_EQ(s->events[0].text[0], 0);
    }
    scratch_end(scratch);
}

static void *record_many(void *arg) {
    UNUSED(arg);
    for (int i = 0; i < 2000; i++) {
        tel_record_ms(TEL_LSP, "shared", 1);
        tel_count(TEL_APP, "hits", 1);
        if (i % 100 == 0) tel_event(TEL_INFO, TEL_APP, "tick %d", i);
    }
    return NULL;
}

TEST(telemetry_threads) {
    tel_reset();
    tel_configure(true, true);
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, record_many, NULL);
    ArenaMark scratch = scratch_begin(NULL);
    for (int i = 0; i < 20; i++) tel_snapshot(scratch.arena); // while they write
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    const TelSeries *s = find_series(snap, TEL_LSP, "shared");
    CHECK(s && s->count == 8000);
    const TelSeries *c = find_series(snap, TEL_APP, "hits");
    CHECK(c && c->sum == 8000);
    CHECK_EQ(snap->event_count, 80);
    scratch_end(scratch);
    tel_configure(false, false);
}

static void make_dir(char *dir) {
    strcpy(dir, "/tmp/wye-tel-XXXXXX");
    CHECK(mkdtemp(dir) != NULL);
}

static void remove_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    char path[600];
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

static bool file_contains(const char *path, const char *needle) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool found = os_read_file(scratch.arena, path, &text) &&
                 str_find(text, str_from_cstr(needle)) != STR_NPOS;
    scratch_end(scratch);
    return found;
}

// A process id that was used and has ended.
static int dead_pid(void) {
    pid_t pid = fork();
    if (pid == 0) _exit(0);
    int status;
    waitpid(pid, &status, 0);
    return (int)pid;
}

TEST(telemetry_diag_previous_sessions) {
    char dir[64], path[600];
    make_dir(dir);
    int crashed = dead_pid(), unclean = dead_pid();
    // One session crashed and left its report; another just did not remove its lock.
    snprintf(path, sizeof path, "%s/session-%d.lock", dir, crashed);
    CHECK(os_write_file(path, S("1\n")));
    snprintf(path, sizeof path, "%s/crash-%d-1700000000.txt", dir, crashed);
    CHECK(os_write_file(path, S("signal: SIGSEGV\n")));
    snprintf(path, sizeof path, "%s/session-%d.lock", dir, unclean);
    CHECK(os_write_file(path, S("1\n")));
    // Reports beyond the limit are pruned, oldest first.
    for (int i = 0; i < TEL_KEEP_REPORTS + 3; i++) {
        snprintf(path, sizeof path, "%s/hang-%d-%d.txt", dir, crashed, 1000 + i);
        CHECK(os_write_file(path, S("x")));
    }
    TelReport prev[8];
    u32 n = 0;
    CHECK(tel_diag_start(dir, "wye test\n", 0, prev, 8, &n));
    CHECK(tel_diag_running());
    CHECK_EQ(n, 2);
    bool saw_crash = false, saw_unclean = false;
    for (u32 i = 0; i < n; i++) {
        if (prev[i].kind == TEL_REPORT_CRASH && prev[i].pid == crashed) {
            saw_crash = true;
            CHECK(file_contains(prev[i].path, "SIGSEGV"));
        }
        if (prev[i].kind == TEL_REPORT_UNCLEAN && prev[i].pid == unclean) saw_unclean = true;
    }
    CHECK(saw_crash && saw_unclean);
    // Their locks are gone, ours is there.
    snprintf(path, sizeof path, "%s/session-%d.lock", dir, crashed);
    CHECK(!os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/session-%d.lock", dir, (int)getpid());
    CHECK(os_file_info(path).exists);
    TelReport reports[64];
    u32 count = tel_diag_reports(dir, reports, 64);
    CHECK_EQ(count, TEL_KEEP_REPORTS);
    CHECK_EQ(reports[0].kind, TEL_REPORT_CRASH); // the newest
    tel_diag_stop();
    CHECK(!tel_diag_running());
    CHECK(!os_file_info(path).exists);
    // A second start finds no previous session: ours ended cleanly.
    CHECK(tel_diag_start(dir, "wye test\n", 0, prev, 8, &n));
    CHECK_EQ(n, 0);
    tel_diag_stop();
    remove_dir(dir);
}

TEST(telemetry_hang_report) {
    char dir[64];
    make_dir(dir);
    tel_reset();
    tel_configure(true, true);
    CHECK(tel_diag_start(dir, "wye test\n", 100, NULL, 0, NULL));
    tel_set_activity("action:test-hang");
    tel_main_busy();
    os_sleep_ms(500); // the watchdog checks every 100 ms
    tel_main_idle();
    os_sleep_ms(300);
    tel_set_activity(NULL);
    tel_diag_stop();
    TelReport reports[4];
    u32 n = tel_diag_reports(dir, reports, 4);
    CHECK_EQ(n, 1);
    if (n) {
        CHECK_EQ(reports[0].kind, TEL_REPORT_HANG);
        CHECK(file_contains(reports[0].path, "action:test-hang"));
        CHECK(file_contains(reports[0].path, "main thread:"));
    }
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    bool blocked = false, over = false;
    for (u32 i = 0; i < snap->event_count; i++) {
        if (strstr(snap->events[i].text, "blocked for more than")) blocked = true;
        if (strstr(snap->events[i].text, "was blocked for")) over = true;
    }
    CHECK(blocked && over);
    const TelSeries *hangs = find_series(snap, TEL_SYSTEM, "hangs");
    CHECK(hangs && hangs->sum == 1);
    scratch_end(scratch);
    tel_configure(false, false);
    remove_dir(dir);
}

TEST(telemetry_crash_report) {
    char dir[64];
    make_dir(dir);
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        // The child: no threads (hang_ms 0), an event, then a crash.
        tel_configure(false, true);
        tel_event(TEL_WARN, TEL_APP, "just before the crash");
        tel_set_activity("action:crash-test");
        tel_diag_start(dir, "wye test header\n", 0, NULL, 0, NULL);
        raise(SIGABRT);
        _exit(3); // not reached: the handler gives the signal back to the default one
    }
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    TelReport reports[4];
    u32 n = tel_diag_reports(dir, reports, 4);
    CHECK_EQ(n, 1);
    if (n) {
        CHECK_EQ(reports[0].kind, TEL_REPORT_CRASH);
        CHECK_EQ(reports[0].pid, (int)pid);
        CHECK(file_contains(reports[0].path, "wye test header"));
        CHECK(file_contains(reports[0].path, "SIGABRT"));
        CHECK(file_contains(reports[0].path, "backtrace:"));
        CHECK(file_contains(reports[0].path, "action:crash-test"));
        CHECK(file_contains(reports[0].path, "just before the crash"));
    }
    // Its lock was left behind: the next start reports the crash.
    TelReport prev[4];
    u32 count = 0;
    CHECK(tel_diag_start(dir, "wye test\n", 0, prev, 4, &count));
    CHECK_EQ(count, 1);
    if (count) CHECK(prev[0].kind == TEL_REPORT_CRASH && prev[0].pid == (int)pid);
    tel_diag_stop();
    remove_dir(dir);
}
