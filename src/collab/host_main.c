// wye-host: shares a folder without a window, for remote development.
//
//   wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] [--read-only]
//            [--no-servers] [--invite-file FILE] FOLDER
//
// Prints the invitation to give to the guests (or writes it to FILE, readable
// by this user only), then serves until it is interrupted. Guests open,
// edit and save the folder's files from their own Wye; language servers run
// here. A relay's password comes from WYE_RELAY_PASSWORD.
#include "collab/hosting.h"
#include "platform/os.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    UNUSED(sig);
    g_stop = 1;
}

int main(int argc, char **argv) {
    const char *relay = NULL, *name = "host", *invite_file = NULL, *folder = NULL;
    long listen_port = 0;
    bool read_only = false, servers = true;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--relay") && i + 1 < argc) {
            relay = argv[++i];
        } else if (!strcmp(argv[i], "--listen") && i + 1 < argc) {
            listen_port = strtol(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
            name = argv[++i];
        } else if (!strcmp(argv[i], "--invite-file") && i + 1 < argc) {
            invite_file = argv[++i];
        } else if (!strcmp(argv[i], "--read-only")) {
            read_only = true;
        } else if (!strcmp(argv[i], "--no-servers")) {
            servers = false;
        } else if (argv[i][0] != '-' && !folder) {
            folder = argv[i];
        } else {
            folder = NULL;
            break;
        }
    }
    if (!folder || listen_port < 0 || listen_port > 65535) {
        fprintf(stderr, "usage: wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] "
                        "[--read-only] [--no-servers] [--invite-file FILE] FOLDER\n");
        return 2;
    }
    ProjectHost *project = project_host_new(folder, servers);
    if (!project) {
        fprintf(stderr, "wye-host: cannot read %s\n", folder);
        return 1;
    }
    Hosting hosting;
    char error[200];
    if (!hosting_start(&hosting, relay, (u16)listen_port, error, sizeof error)) {
        fprintf(stderr, "wye-host: %s\n", error);
        return 1;
    }
    Session *session = session_new(&(SessionConfig){.host = true,
                                                    .invitation = hosting.invitation,
                                                    .password = getenv("WYE_RELAY_PASSWORD"),
                                                    .name = name,
                                                    .guests_read_only = read_only,
                                                    .root = project_host_root(project),
                                                    .ops = project_host_ops(project)});
    project_host_publish(project, session);
    if (invite_file) {
        int fd = open(invite_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        bool ok = fd >= 0 && write(fd, hosting.shown, strlen(hosting.shown)) > 0 &&
                  write(fd, "\n", 1) == 1;
        if (fd >= 0) close(fd);
        if (!ok) {
            fprintf(stderr, "wye-host: cannot write %s\n", invite_file);
            return 1;
        }
        printf("wye-host: sharing %s; the invitation is in %s\n", project_host_root(project),
               invite_file);
    } else {
        printf("wye-host: sharing %s\nInvitation (whoever has it can join):\n%s\n",
               project_host_root(project), hosting.shown);
    }
    fflush(stdout);
    struct sigaction sa = {.sa_handler = on_signal};
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    SessionState last = SESSION_CONNECTING;
    u32 people = 1;
    while (!g_stop && session_state(session) != SESSION_ENDED) {
        session_poll(session);
        project_host_tick(project, session);
        SessionState state = session_state(session);
        if (state != last && state != SESSION_ONLINE)
            fprintf(stderr, "wye-host: %s\n", session_error(session));
        last = state;
        const Participant *list;
        u32 online = 0, n = session_participants(session, &list);
        for (u32 i = 0; i < n; i++) online += list[i].online;
        if (online != people) printf("wye-host: %u guest%s\n", online - 1, online == 2 ? "" : "s");
        people = online;
        fflush(stdout);
        os_sleep_ms(5);
    }
    int code = 0;
    if (session_state(session) == SESSION_ENDED) {
        fprintf(stderr, "wye-host: %s\n", session_error(session));
        code = 1;
    }
    session_free(session);
    // What guests typed and nobody saved is not thrown away.
    u32 unsaved = project_host_save_all(project);
    if (unsaved)
        printf("wye-host: saved %u file%s with unsaved changes\n", unsaved,
               unsaved == 1 ? "" : "s");
    hosting_stop(&hosting);
    project_host_free(project);
    return code;
}
