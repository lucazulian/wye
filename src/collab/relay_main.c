// wye-relay: the server through which a host and its guests reach each other.
//
//   wye-relay [--port N] [--bind ADDRESS] [--port-file FILE]
//
// Listens on port N (4747 by default; 0 picks a free one, written to FILE if
// given). A password, if wanted, comes from the environment variable
// WYE_RELAY_PASSWORD, never from the command line. The relay forwards sealed
// bytes and cannot read them: see docs/phase-11-collaboration.md.
//
// SIGUSR1 hangs up on everybody while keeping the rooms: the test hook for a
// lost connection.
#include "collab/relay.h"
#include "platform/socket.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

static volatile sig_atomic_t g_stop, g_drop;

static void on_signal(int sig) {
    if (sig == SIGUSR1)
        g_drop = 1;
    else
        g_stop = 1;
}

int main(int argc, char **argv) {
    const char *bind_to = NULL, *port_file = NULL;
    long port = 4747;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            port = strtol(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--bind") && i + 1 < argc) {
            bind_to = argv[++i];
        } else if (!strcmp(argv[i], "--port-file") && i + 1 < argc) {
            port_file = argv[++i];
        } else {
            fprintf(stderr, "usage: wye-relay [--port N] [--bind ADDRESS] [--port-file FILE]\n");
            return 2;
        }
    }
    if (port < 0 || port > 65535) {
        fprintf(stderr, "wye-relay: not a port\n");
        return 2;
    }
    u16 bound = 0;
    int fd = socket_listen(bind_to, (u16)port, &bound);
    if (fd < 0) {
        fprintf(stderr, "wye-relay: cannot listen on port %ld: %s\n", port, strerror(errno));
        return 1;
    }
    const char *password = getenv("WYE_RELAY_PASSWORD");
    Relay *relay = relay_new(fd, &(RelayConfig){.password = password});
    struct sigaction sa = {.sa_handler = on_signal};
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    if (port_file) {
        FILE *f = fopen(port_file, "w");
        if (!f) {
            fprintf(stderr, "wye-relay: cannot write %s\n", port_file);
            return 1;
        }
        fprintf(f, "%u\n", (unsigned)bound);
        fclose(f);
    }
    printf("wye-relay: listening on port %u%s\n", (unsigned)bound,
           password && *password ? ", with a password" : "");
    fflush(stdout);
    while (!g_stop) {
        if (g_drop) {
            g_drop = 0;
            printf("wye-relay: hanging up on %u connections\n", relay_connection_count(relay));
            fflush(stdout);
            relay_drop_all(relay);
        }
        relay_step(relay, 500);
    }
    relay_free(relay);
    return 0;
}
