#include "platform/crash.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__) || defined(__GLIBC__)
#include <execinfo.h>
#define WYE_HAVE_BACKTRACE 1
#endif

static const int k_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
#define DUMP_SIGNAL SIGUSR2

static struct sigaction g_old[ARRAY_LEN(k_signals)], g_old_dump;
static char g_path[1024], g_header[1024];
static CrashExtra g_extra;
static atomic_bool g_installed;
static atomic_int g_entered;
// The main thread's handlers run here, so that a stack overflow can still be reported.
static char g_altstack[128 * 1024];
static bool g_altstack_set;

static pthread_t g_main;
static atomic_bool g_main_known;
// The handshake of a dump: the watchdog asks, the main thread's handler writes.
enum { DUMP_IDLE, DUMP_ASKED, DUMP_WRITING, DUMP_DONE };
static atomic_int g_dump_state;
static atomic_int g_dump_fd = -1;

void os_fd_putn(int fd, const char *s, usize n) {
    while (n > 0) {
        ssize_t w = write(fd, s, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        s += w;
        n -= (usize)w;
    }
}

void os_fd_puts(int fd, const char *s) {
    os_fd_putn(fd, s, strlen(s));
}

void os_fd_put_u64(int fd, u64 v) {
    char buf[24];
    usize i = sizeof buf;
    do {
        buf[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    os_fd_putn(fd, buf + i, sizeof buf - i);
}

static void put_hex(int fd, uintptr_t v) {
    char buf[2 + 2 * sizeof v];
    usize i = sizeof buf;
    do {
        buf[--i] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (v);
    buf[--i] = 'x';
    buf[--i] = '0';
    os_fd_putn(fd, buf + i, sizeof buf - i);
}

static const char *signal_name(int sig) {
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV (invalid memory access)";
    case SIGBUS:
        return "SIGBUS (bad memory access)";
    case SIGILL:
        return "SIGILL (illegal instruction)";
    case SIGFPE:
        return "SIGFPE (arithmetic error)";
    case SIGABRT:
        return "SIGABRT (aborted, often a failed assertion)";
    case SIGTRAP:
        return "SIGTRAP (trap)";
    default:
        return "signal";
    }
}

static void write_backtrace(int fd) {
#ifdef WYE_HAVE_BACKTRACE
    void *frames[64];
    int n = backtrace(frames, (int)ARRAY_LEN(frames));
    backtrace_symbols_fd(frames, n, fd);
#else
    os_fd_puts(fd, "(no backtrace on this platform)\n");
#endif
}

static void on_crash(int sig, siginfo_t *info, void *context) {
    UNUSED(context);
    int saved = errno;
    // A crash while reporting one goes straight to the previous handler.
    if (atomic_exchange(&g_entered, 1) == 0) {
        int fd = open(g_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0) {
            os_fd_puts(fd, g_header);
            os_fd_puts(fd, "signal: ");
            os_fd_puts(fd, signal_name(sig));
            os_fd_puts(fd, "\n");
            if (info && (sig == SIGSEGV || sig == SIGBUS)) {
                os_fd_puts(fd, "address: ");
                put_hex(fd, (uintptr_t)info->si_addr);
                os_fd_puts(fd, "\n");
            }
            os_fd_puts(fd, "time: ");
            os_fd_put_u64(fd, (u64)time(NULL));
            os_fd_puts(fd, "\n\nbacktrace:\n");
            write_backtrace(fd);
            if (g_extra) g_extra(fd);
            close(fd);
        }
    }
    // Give the signal back to the handler that was there before: it stays pending while
    // this one runs and is delivered, in the context of the fault, when it returns.
    for (usize i = 0; i < ARRAY_LEN(k_signals); i++)
        if (k_signals[i] == sig) sigaction(sig, &g_old[i], NULL);
    raise(sig);
    errno = saved;
}

static void on_dump(int sig, siginfo_t *info, void *context) {
    UNUSED(sig), UNUSED(info), UNUSED(context);
    int saved = errno;
    int expected = DUMP_ASKED;
    if (atomic_compare_exchange_strong(&g_dump_state, &expected, DUMP_WRITING)) {
        write_backtrace(atomic_load(&g_dump_fd));
        atomic_store(&g_dump_state, DUMP_DONE);
    }
    errno = saved;
}

bool os_crash_install(const char *path, const char *header, CrashExtra extra) {
    if (strlen(path) >= sizeof g_path) return false;
    // The handlers read these: block them while they change.
    sigset_t all, prev;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &prev);
    memcpy(g_path, path, strlen(path) + 1);
    usize hn = MIN(strlen(header), sizeof g_header - 1);
    memcpy(g_header, header, hn);
    g_header[hn] = 0;
    g_extra = extra;
    pthread_sigmask(SIG_SETMASK, &prev, NULL);
    if (atomic_load(&g_installed)) return true;
#ifdef WYE_HAVE_BACKTRACE
    // The first call may load the unwinder, which a signal handler must not have to do.
    void *warm[4];
    backtrace(warm, 4);
#endif
    if (!g_altstack_set) {
        stack_t cur;
        if (sigaltstack(NULL, &cur) == 0 && (cur.ss_flags & SS_DISABLE)) {
            stack_t ss = {.ss_sp = g_altstack, .ss_size = sizeof g_altstack, .ss_flags = 0};
            sigaltstack(&ss, NULL);
        }
        g_altstack_set = true;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    atomic_store(&g_entered, 0);
    for (usize i = 0; i < ARRAY_LEN(k_signals); i++) sigaction(k_signals[i], &sa, &g_old[i]);
    sa.sa_sigaction = on_dump;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(DUMP_SIGNAL, &sa, &g_old_dump);
    atomic_store(&g_installed, true);
    return true;
}

void os_crash_uninstall(void) {
    if (!atomic_exchange(&g_installed, false)) return;
    for (usize i = 0; i < ARRAY_LEN(k_signals); i++) sigaction(k_signals[i], &g_old[i], NULL);
    sigaction(DUMP_SIGNAL, &g_old_dump, NULL);
}

bool os_crash_installed(void) {
    return atomic_load(&g_installed);
}

void os_crash_mark_main(void) {
    g_main = pthread_self();
    atomic_store(&g_main_known, true);
}

bool os_crash_dump_main(int fd, u32 timeout_ms) {
    if (!atomic_load(&g_main_known) || !atomic_load(&g_installed)) return false;
    atomic_store(&g_dump_fd, fd);
    atomic_store(&g_dump_state, DUMP_ASKED);
    if (pthread_kill(g_main, DUMP_SIGNAL) != 0) {
        atomic_store(&g_dump_state, DUMP_IDLE);
        return false;
    }
    for (u32 waited = 0;; waited += 5) {
        if (atomic_load(&g_dump_state) == DUMP_DONE) break;
        if (waited >= timeout_ms) {
            // Withdraw the request, unless the handler has already started writing.
            int expected = DUMP_ASKED;
            if (atomic_compare_exchange_strong(&g_dump_state, &expected, DUMP_IDLE)) return false;
        }
        struct timespec ts = {0, 5000000};
        nanosleep(&ts, NULL);
    }
    atomic_store(&g_dump_state, DUMP_IDLE);
    return true;
}

bool os_process_exists(int pid) {
    if (pid <= 0) return false;
    return kill(pid, 0) == 0 || errno == EPERM;
}

int os_pid(void) {
    return (int)getpid();
}
