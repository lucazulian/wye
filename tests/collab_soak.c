// A long run of the whole collaboration stack between real processes.
//
//   collab_soak SECONDS [GUESTS] [SEED]
//
// Forks a relay, a host of a folder made for the run (the code of wye-host)
// and GUESTS guests (3 by default), all talking over loopback TCP. Everybody
// types, undoes and redoes in the same three files for SECONDS; guests cut
// their own connection at random, and the relay hangs up on everybody now
// and then. At the end the host saves, each guest writes down what it has,
// and the parent compares the files byte for byte. Exit code 0 when they match.
#include "base/rng.h"
#include "collab/crypto.h"
#include "collab/hosting.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define FILES 3
#define SETTLE_NS 12000000000ull
static const char *const k_files[FILES] = {"a.txt", "src/b.txt", "c.md"};

static volatile sig_atomic_t g_drop, g_stop;

static void on_signal(int sig) {
    if (sig == SIGUSR1)
        g_drop = 1;
    else
        g_stop = 1;
}

static int run_relay(int listen_fd) {
    Relay *relay = relay_new(listen_fd, NULL);
    struct sigaction sa = {.sa_handler = on_signal};
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    while (!g_stop) {
        if (g_drop) {
            g_drop = 0;
            relay_drop_all(relay);
        }
        relay_step(relay, 100);
    }
    relay_free(relay);
    return 0;
}

static u64 random_edit(Rng *rng, Buffer *b) {
    static const char *words[] = {"a", "hello ", "\n", "日本", "🙂", "xyz", "the quick ", "}"};
    u32 len = buf_len(b), start = len ? rng_below(rng, len + 1) : 0;
    u32 kind = rng_below(rng, 12);
    if (kind == 0)
        return buf_undo(b) != NULL;
    else if (kind == 1)
        return buf_redo(b) != NULL;
    // Texts neither vanish nor grow without bound.
    u32 cut = len > 6000 ? rng_below(rng, 14) : rng_below(rng, 5);
    return buf_edit(b, start, MIN(len, start + cut),
                    str_from_cstr(words[rng_below(rng, ARRAY_LEN(words))])) != NULL;
}

static int run_host(const char *dir, const Invitation *inv, u64 stop_ns, u64 seed) {
    ProjectHost *project = project_host_new(dir, false);
    if (!project) return 2;
    Session *s = session_new(&(SessionConfig){.host = true,
                                              .invitation = *inv,
                                              .name = "host",
                                              .root = project_host_root(project),
                                              .ops = project_host_ops(project)});
    project_host_publish(project, s);
    Buffer *bufs[FILES];
    for (int i = 0; i < FILES; i++) {
        bufs[i] = project_host_buffer(project, k_files[i]);
        if (!bufs[i]) return 2;
    }
    Rng rng = rng_seed(seed);
    u64 ops = 0, drops = 0, next = 0;
    SessionState last = SESSION_CONNECTING;
    for (;;) {
        u64 now = os_now_ns();
        if (now >= stop_ns + SETTLE_NS) break;
        session_poll(s);
        project_host_tick(project, s);
        if (session_state(s) != last) {
            if (last == SESSION_ONLINE) drops++;
            last = session_state(s);
        }
        if (now < stop_ns && now >= next) {
            ops += random_edit(&rng, bufs[rng_below(&rng, FILES)]);
            next = now + (10 + rng_below(&rng, 70)) * 1000000ull;
        }
        os_sleep_ms(1);
    }
    bool online = session_state(s) == SESSION_ONLINE;
    const Participant *people;
    u32 n = session_participants(s, &people);
    session_free(s);
    project_host_save_all(project);
    usize bytes = 0;
    for (int i = 0; i < FILES; i++) bytes += buf_len(bufs[i]);
    printf("host: %llu edits, lost its connection %llu times, %u participants, %zu bytes of text\n",
           (unsigned long long)ops, (unsigned long long)drops, n, bytes);
    fflush(stdout);
    project_host_free(project);
    return online ? 0 : 3;
}

static int run_guest(const char *dir, const Invitation *inv, u64 stop_ns, u64 seed, int index) {
    char name[32];
    snprintf(name, sizeof name, "guest %d", index);
    Session *s = session_new(&(SessionConfig){.invitation = *inv, .name = name});
    Buffer *bufs[FILES] = {0};
    bool asked[FILES] = {0};
    Rng rng = rng_seed(seed);
    u64 ops = 0, drops = 0, saves = 0, next = 0, gone = 0, offline_ops = 0;
    u64 next_drop = os_now_ns() + (5 + rng_below(&rng, 20)) * 1000000000ull;
    for (;;) {
        u64 now = os_now_ns();
        if (now >= stop_ns + SETTLE_NS) break;
        session_poll(s);
        SessionEvent ev;
        while (session_next_event(s, &ev)) {
            for (int i = 0; i < FILES; i++) {
                if (ev.kind == SEV_OPENED && str_eq(ev.path, str_from_cstr(k_files[i])))
                    bufs[i] = ev.buf;
                if (ev.kind == SEV_OPEN_FAILED && str_eq(ev.path, str_from_cstr(k_files[i])))
                    asked[i] = false;
            }
            if (ev.kind == SEV_OPEN_FAILED) memset(asked, 0, sizeof asked); // ask again
            if (ev.kind == SEV_SAVED && ev.ok) saves++;
            if (ev.kind == SEV_GONE) gone++;
        }
        bool online = session_state(s) == SESSION_ONLINE;
        for (int i = 0; i < FILES && online; i++) {
            if (bufs[i] || asked[i]) continue;
            session_open(s, str_from_cstr(k_files[i]));
            asked[i] = true;
        }
        if (now < stop_ns && now >= next) {
            Buffer *b = bufs[rng_below(&rng, FILES)];
            if (b) {
                u64 did = random_edit(&rng, b);
                ops += did;
                if (!online) offline_ops += did;
                if (online && rng_below(&rng, 400) == 0) session_save(s, b);
            }
            next = now + (10 + rng_below(&rng, 70)) * 1000000ull;
        }
        // Not in the last stretch: everybody must be back to compare.
        if (now >= next_drop && now + 8000000000ull < stop_ns) {
            session_debug_drop(s);
            drops++;
            next_drop = now + (5 + rng_below(&rng, 25)) * 1000000000ull;
        }
        os_sleep_ms(1);
    }
    int code = session_state(s) == SESSION_ONLINE && !gone ? 0 : 3;
    for (int i = 0; i < FILES; i++) {
        if (!bufs[i] || buf_deferred_count(bufs[i]) || !session_buffer_attached(s, bufs[i])) {
            code = 4;
            continue;
        }
        buf_check(bufs[i]);
        ArenaMark scratch = scratch_begin(NULL);
        char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/../guest%d-%d.out", dir,
                                                     index, i));
        if (!os_write_file(path, rope_to_str(buf_text(bufs[i]), scratch.arena))) code = 5;
        scratch_end(scratch);
    }
    printf("guest %d: %llu edits (%llu while cut off), cut its connection %llu times, %llu saves\n",
           index, (unsigned long long)ops, (unsigned long long)offline_ops,
           (unsigned long long)drops, (unsigned long long)saves);
    for (int i = 0; i < FILES; i++) {
        if (!bufs[i]) continue;
        session_close(s, bufs[i]);
        buf_free(bufs[i]);
    }
    session_free(s);
    fflush(stdout);
    return code;
}

static bool same_file(const char *a, const char *b, usize *size) {
    Arena *arena = arena_new(0);
    Str x, y;
    bool ok = os_read_file(arena, a, &x) && os_read_file(arena, b, &y) && str_eq(x, y);
    if (ok) *size += x.len;
    arena_free(arena);
    return ok;
}

int main(int argc, char **argv) {
    long seconds = argc > 1 ? strtol(argv[1], NULL, 10) : 30;
    long guests = argc > 2 ? strtol(argv[2], NULL, 10) : 3;
    u64 seed = argc > 3 ? strtoull(argv[3], NULL, 10) : (u64)getpid();
    if (seconds < 20 || guests < 1 || guests > 8) {
        fprintf(stderr, "usage: collab_soak SECONDS(>=20) [GUESTS 1..8] [SEED]\n");
        return 2;
    }
    char base[256], dir[300], path[400];
    snprintf(base, sizeof base, "/tmp/wye-collab-soak-XXXXXX");
    if (!mkdtemp(base)) return 2;
    snprintf(dir, sizeof dir, "%s/project", base);
    snprintf(path, sizeof path, "%s/src", dir);
    mkdir(dir, 0755);
    mkdir(path, 0755);
    for (int i = 0; i < FILES; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, k_files[i]);
        os_write_file(path, S("the first line\nand a second one\n"));
    }
    u16 port = 0;
    int listen_fd = socket_listen("127.0.0.1", 0, &port);
    if (listen_fd < 0) return 2;
    Invitation inv = {.port = port};
    snprintf(inv.host, sizeof inv.host, "127.0.0.1");
    crypto_random(inv.room, sizeof inv.room);
    crypto_random(inv.secret, sizeof inv.secret);
    u64 stop_ns = os_now_ns() + (u64)seconds * 1000000000ull;
    printf("collab_soak: %ld s, %ld guests, seed %llu, in %s\n", seconds, guests,
           (unsigned long long)seed, base);
    fflush(stdout);

    // Every process is forked before it has a thread of its own.
    pid_t relay = fork();
    if (relay == 0) _exit(run_relay(listen_fd));
    close(listen_fd);
    pid_t host = fork();
    if (host == 0) _exit(run_host(dir, &inv, stop_ns, seed * 31 + 1));
    pid_t guest[8];
    for (int i = 0; i < guests; i++) {
        guest[i] = fork();
        if (guest[i] == 0) _exit(run_guest(dir, &inv, stop_ns, seed * 31 + 2 + (u64)i, i));
    }
    // The relay hangs up on everybody now and then.
    Rng rng = rng_seed(seed);
    u32 hangups = 0;
    u64 next = os_now_ns() + (8 + rng_below(&rng, 10)) * 1000000000ull;
    while (os_now_ns() + 10000000000ull < stop_ns) {
        if (os_now_ns() >= next) {
            kill(relay, SIGUSR1);
            hangups++;
            next = os_now_ns() + (10 + rng_below(&rng, 30)) * 1000000000ull;
        }
        os_sleep_ms(50);
    }
    bool ok = true;
    int status = 0;
    for (int i = 0; i < guests; i++) {
        if (waitpid(guest[i], &status, 0) != guest[i] || !WIFEXITED(status) ||
            WEXITSTATUS(status) != 0) {
            printf("guest %d failed (status %d)\n", i, status);
            ok = false;
        }
    }
    if (waitpid(host, &status, 0) != host || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        printf("the host failed (status %d)\n", status);
        ok = false;
    }
    kill(relay, SIGTERM);
    waitpid(relay, &status, 0);
    usize bytes = 0;
    for (int g = 0; g < guests; g++) {
        for (int i = 0; i < FILES; i++) {
            char mine[400];
            snprintf(path, sizeof path, "%s/%s", dir, k_files[i]);
            snprintf(mine, sizeof mine, "%s/guest%d-%d.out", base, g, i);
            if (same_file(path, mine, &bytes)) continue;
            printf("DIFFERENT: %s and %s\n", path, mine);
            ok = false;
        }
    }
    printf("collab_soak: the relay hung up on everybody %u times; %ld x %d texts compared with "
           "the host's files (%zu bytes): %s\n",
           hangups, guests, FILES, bytes, ok ? "all the same" : "FAILED");
    return ok ? 0 : 1;
}
