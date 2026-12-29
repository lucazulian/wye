// Diagnostics on disk: the session lock, crash reports and hang reports, and the
// watchdog thread that notices when the main thread stops answering.
#include "telemetry/telemetry.h"
#include "telemetry/internal.h"
#include "base/arena.h"
#include "platform/crash.h"
#include "platform/os.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake = PTHREAD_COND_INITIALIZER;
static bool g_running, g_stop, g_watching; // g_watching: the watchdog thread is running
static pthread_t g_watchdog;
static char g_dir[512], g_header[1024], g_lock_path[600];
static i64 g_session_time;

static atomic_bool g_active; // read by the main thread every turn: no lock
static atomic_uint g_hang_ms;
// What the main thread said last: busy or idle, since when, and a sequence that changes
// with every call, so the watchdog can tell one long turn from many short ones.
static atomic_bool g_busy;
static atomic_ullong g_beat_ns, g_beat_seq;

void tel_main_busy(void) {
    if (!atomic_load_explicit(&g_active, memory_order_relaxed)) return;
    atomic_store(&g_beat_ns, os_now_ns());
    atomic_store(&g_busy, true);
    atomic_fetch_add(&g_beat_seq, 1);
}

void tel_main_idle(void) {
    if (!atomic_load_explicit(&g_active, memory_order_relaxed)) return;
    atomic_store(&g_beat_ns, os_now_ns());
    atomic_store(&g_busy, false);
    atomic_fetch_add(&g_beat_seq, 1);
}

// --- report files ---------------------------------------------------------------

// "crash-123-1700000000.txt" -> kind, pid, time. False for any other name.
static bool parse_report_name(const char *name, TelReport *r) {
    int kind;
    const char *rest;
    if (!strncmp(name, "crash-", 6))
        kind = TEL_REPORT_CRASH, rest = name + 6;
    else if (!strncmp(name, "hang-", 5))
        kind = TEL_REPORT_HANG, rest = name + 5;
    else
        return false;
    char *end;
    long pid = strtol(rest, &end, 10);
    if (end == rest || *end != '-' || pid <= 0) return false;
    rest = end + 1;
    long long t = strtoll(rest, &end, 10);
    if (end == rest || strcmp(end, ".txt") != 0 || t < 0) return false;
    r->kind = (u8)kind;
    r->pid = (int)pid;
    r->time = (i64)t;
    return true;
}

static int report_newest_first(const void *a, const void *b) {
    const TelReport *x = a, *y = b;
    if (x->time != y->time) return x->time > y->time ? -1 : 1;
    return strcmp(y->path, x->path);
}

// Every report in dir, newest first, in a malloc'd array.
static TelReport *list_reports(const char *dir, u32 *count) {
    *count = 0;
    DIR *d = opendir(dir);
    if (!d) return NULL;
    TelReport *all = NULL;
    u32 cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        TelReport r = {0};
        if (!parse_report_name(e->d_name, &r)) continue;
        if (snprintf(r.path, sizeof r.path, "%s/%s", dir, e->d_name) >= (int)sizeof r.path)
            continue;
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            all = realloc(all, cap * sizeof *all);
            ASSERT(all);
        }
        all[(*count)++] = r;
    }
    closedir(d);
    if (*count) qsort(all, *count, sizeof *all, report_newest_first);
    return all;
}

u32 tel_diag_reports(const char *dir, TelReport *out, u32 max) {
    u32 count;
    TelReport *all = list_reports(dir, &count);
    u32 n = MIN(count, max);
    if (n) memcpy(out, all, n * sizeof *out);
    free(all);
    return n;
}

static void prune_reports(const char *dir) {
    u32 count;
    TelReport *all = list_reports(dir, &count);
    for (u32 i = TEL_KEEP_REPORTS; i < count; i++) os_remove_file(all[i].path);
    free(all);
}

// --- crash handler --------------------------------------------------------------

static void crash_extra(int fd) {
    const char *panic = wye_panic_message();
    if (*panic) {
        os_fd_puts(fd, "\nassertion: ");
        os_fd_puts(fd, panic);
        os_fd_puts(fd, "\n");
    }
    const char *activity = tel_activity();
    if (*activity) {
        os_fd_puts(fd, "\nactivity: ");
        os_fd_puts(fd, activity);
        os_fd_puts(fd, "\n");
    }
    os_fd_puts(fd, "\nrecent events:\n");
    tel_write_recent_events(fd, 40);
}

// --- watchdog -------------------------------------------------------------------

static void write_hang_report(u64 blocked_ms, const char *activity) {
    i64 now = (i64)time(NULL);
    char path[600];
    snprintf(path, sizeof path, "%s/hang-%d-%lld.txt", g_dir, os_pid(), (long long)now);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    char line[256];
    snprintf(line, sizeof line, "the main thread has been busy for %llu ms\nactivity: %s\n\n",
             (unsigned long long)blocked_ms, *activity ? activity : "(none)");
    os_fd_puts(fd, g_header);
    os_fd_puts(fd, line);
    os_fd_puts(fd, "main thread:\n");
    if (!os_crash_dump_main(fd, 1000))
        os_fd_puts(fd, "(it did not answer: blocked with signals masked, or no handler)\n");
    os_fd_puts(fd, "\nrecent events:\n");
    tel_write_recent_events(fd, 40);
    close(fd);
    prune_reports(g_dir);
}

static void *watchdog_main(void *arg) {
    UNUSED(arg);
    u64 reported_seq = 0, reported_start = 0;
    char activity[TEL_EVENT_MAX] = "";
    pthread_mutex_lock(&g_lock);
    while (!g_stop) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 100 * 1000000L;
        if (until.tv_nsec >= 1000000000L) until.tv_sec++, until.tv_nsec -= 1000000000L;
        pthread_cond_timedwait(&g_wake, &g_lock, &until);
        if (g_stop) break;
        pthread_mutex_unlock(&g_lock);

        u64 seq = atomic_load(&g_beat_seq), beat = atomic_load(&g_beat_ns);
        bool busy = atomic_load(&g_busy);
        u64 now = os_now_ns(), limit = (u64)atomic_load(&g_hang_ms) * 1000000ull;
        if (!limit) busy = false; // hang reports were turned off
        if (reported_seq && seq != reported_seq) {
            // The hang reported is over: how long it lasted in all.
            f64 ms = (f64)(beat - reported_start) / 1e6;
            tel_event(TEL_WARN, TEL_SYSTEM, "main thread was blocked for %.1f s during %s",
                      ms / 1000, *activity ? activity : "(no activity)");
            tel_record_ms(TEL_SYSTEM, "main thread blocked", ms);
            reported_seq = 0;
        }
        if (busy && !reported_seq && seq && now > beat && now - beat >= limit) {
            snprintf(activity, sizeof activity, "%s", tel_activity());
            u64 ms = (now - beat) / 1000000ull;
            tel_event(TEL_ERROR, TEL_SYSTEM, "main thread blocked for more than %llu ms during %s",
                      (unsigned long long)ms, *activity ? activity : "(no activity)");
            tel_count(TEL_SYSTEM, "hangs", 1);
            write_hang_report(ms, activity);
            reported_seq = seq;
            reported_start = beat;
        }
        pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

// --- start and stop -------------------------------------------------------------

static void find_previous(TelReport *previous, u32 max, u32 *count) {
    DIR *d = opendir(g_dir);
    if (!d) return;
    u32 crashes;
    TelReport *reports = list_reports(g_dir, &crashes);
    struct dirent *e;
    while ((e = readdir(d))) {
        int pid;
        char tail[8];
        if (sscanf(e->d_name, "session-%d.%7s", &pid, tail) != 2 || strcmp(tail, "lock") != 0)
            continue;
        if (pid == os_pid() || os_process_exists(pid)) continue;
        char lock[600];
        snprintf(lock, sizeof lock, "%s/%s", g_dir, e->d_name);
        TelReport r = {.kind = TEL_REPORT_UNCLEAN, .pid = pid};
        r.time = os_file_info(lock).mtime_ns / 1000000000;
        // The crash report of that process, if its handler got to write one.
        for (u32 i = 0; i < crashes; i++)
            if (reports[i].kind == TEL_REPORT_CRASH && reports[i].pid == pid) {
                r = reports[i];
                break;
            }
        os_remove_file(lock);
        if (*count < max) previous[(*count)++] = r;
    }
    closedir(d);
    free(reports);
    if (*count > 1) qsort(previous, *count, sizeof *previous, report_newest_first);
}

bool tel_diag_start(const char *dir, const char *header, u32 hang_ms, TelReport *previous, u32 max,
                    u32 *previous_count) {
    if (previous_count) *previous_count = 0;
    pthread_mutex_lock(&g_lock);
    if (g_running) {
        pthread_mutex_unlock(&g_lock);
        return true;
    }
    if (strlen(dir) >= sizeof g_dir - 64 || !os_make_dir(dir)) {
        pthread_mutex_unlock(&g_lock);
        return false;
    }
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    snprintf(g_header, sizeof g_header, "%s", header);
    g_session_time = (i64)time(NULL);
    if (previous && previous_count) find_previous(previous, max, previous_count);
    prune_reports(g_dir);

    snprintf(g_lock_path, sizeof g_lock_path, "%s/session-%d.lock", g_dir, os_pid());
    char started[32];
    int n = snprintf(started, sizeof started, "%lld\n", (long long)g_session_time);
    // Without its mark this run is not found unfinished by the next: nothing to tell here.
    os_write_file(g_lock_path, (Str){started, (usize)n});

    char crash[600];
    snprintf(crash, sizeof crash, "%s/crash-%d-%lld.txt", g_dir, os_pid(),
             (long long)g_session_time);
    os_crash_mark_main();
    os_crash_install(crash, g_header, crash_extra);

    atomic_store(&g_busy, false);
    atomic_store(&g_beat_seq, 0);
    atomic_store(&g_active, true);
    g_stop = false;
    g_running = true;
    pthread_mutex_unlock(&g_lock);
    tel_diag_set_hang_ms(hang_ms);
    return true;
}

void tel_diag_stop(void) {
    pthread_mutex_lock(&g_lock);
    if (!g_running) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_stop = true;
    pthread_cond_signal(&g_wake);
    bool watching = g_watching;
    g_watching = false;
    pthread_mutex_unlock(&g_lock);
    if (watching) pthread_join(g_watchdog, NULL);
    pthread_mutex_lock(&g_lock);
    atomic_store(&g_active, false);
    os_crash_uninstall();
    os_remove_file(g_lock_path);
    g_running = false;
    pthread_mutex_unlock(&g_lock);
}

bool tel_diag_running(void) {
    pthread_mutex_lock(&g_lock);
    bool running = g_running;
    pthread_mutex_unlock(&g_lock);
    return running;
}

void tel_diag_set_hang_ms(u32 hang_ms) {
    atomic_store(&g_hang_ms, hang_ms ? CLAMP(hang_ms, 100, 600000) : 0);
    // The watchdog starts with the first threshold that is not 0, and then stays.
    pthread_mutex_lock(&g_lock);
    if (g_running && hang_ms && !g_watching)
        g_watching = pthread_create(&g_watchdog, NULL, watchdog_main, NULL) == 0;
    pthread_mutex_unlock(&g_lock);
}
