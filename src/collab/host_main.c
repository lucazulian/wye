// wye-host: shares a folder without a window, for remote development.
//
//   wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] [--read-only]
//            [--no-servers] [--invite-file FILE] FOLDER
//   wye-host --stdio [--no-servers] FOLDER
//   wye-host --python-env [--trusted] [--interpreter PATH] FOLDER
//
// Prints the invitation to give to the guests (or writes it to FILE, readable
// by this user only), then serves until it is interrupted. Guests open,
// edit and save the folder's files from their own Wye; language servers run
// here. A relay's password comes from WYE_RELAY_PASSWORD.
//
// With --stdio it is the far side of Open Remote Project (collab/remote.h): ssh or docker exec
// started it, the first line of stdin is the invitation, and stdin and stdout are then the
// connection to the editor's own relay. It ends when they close.
//
// With --python-env it prints which Python the folder uses, as one line of JSON
// (workspace/python_env.h), and ends: the editor asks it for a remote project. The folder's own
// environment is the answer only with --trusted.
#include "base/secret.h"
#include "collab/hosting.h"
#include "collab/remote.h"
#include "platform/os.h"
#include "workspace/config.h"
#include "workspace/hot_exit.h"
#include "workspace/python_env.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    UNUSED(sig);
    g_stop = 1;
}

// Waits for the session to end, then saves what guests left unsaved.
static int serve(Session *session, ProjectHost *project, bool stdio) {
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
        if (online != people && !stdio)
            printf("wye-host: %u guest%s\n", online - 1, online == 2 ? "" : "s");
        people = online;
        fflush(stdout);
        os_sleep_ms(5);
    }
    int code = 0;
    // Over stdio the end of the connection is the end of the work, not a failure.
    if (session_state(session) == SESSION_ENDED && !stdio) {
        fprintf(stderr, "wye-host: %s\n", session_error(session));
        code = 1;
    }
    session_free(session);
    // What guests typed and nobody saved is not thrown away: it goes to the files, and what
    // cannot (a file changed on disk meanwhile, one that cannot be written) where a Wye that
    // opens the folder on this machine brings unsaved texts back from.
    ArenaMark scratch = scratch_begin(NULL);
    Str keep =
        hot_exit_dir(scratch.arena,
                     config_session_path(scratch.arena, str_from_cstr(project_host_root(project))));
    HostSaved all = project_host_save_all(project, keep);
    if (all.saved)
        fprintf(stdio ? stderr : stdout, "wye-host: saved %u file%s with unsaved changes\n",
                all.saved, all.saved == 1 ? "" : "s");
    if (all.kept)
        fprintf(stderr,
                "wye-host: %u file%s not saved; the text is in %.*s, and Wye shows it when it "
                "next opens the folder here\n",
                all.kept, all.kept == 1 ? "" : "s", STR_ARG(keep));
    if (all.lost)
        fprintf(stderr, "wye-host: %u file%s not saved, and the text could not be kept\n", all.lost,
                all.lost == 1 ? "" : "s");
    scratch_end(scratch);
    // Changes that did not reach their files are a failure, however the session ended.
    if (all.kept || all.lost) code = 1;
    return code;
}

static int serve_stdio(const char *folder, const char *name, bool servers) {
    Invitation inv;
    if (!remote_read_invitation(0, &inv)) {
        fprintf(stderr, "wye-host: the first line of stdin is not an invitation\n");
        return 2;
    }
    // stdin and stdout are the connection from now on: nothing else may read or write them.
    int in = dup(0), out = dup(1);
    int null_fd = open("/dev/null", O_RDONLY);
    if (in < 0 || out < 0 || null_fd < 0 || dup2(null_fd, 0) < 0 || dup2(2, 1) < 0) {
        fprintf(stderr, "wye-host: cannot take over stdin and stdout\n");
        return 1;
    }
    close(null_fd);
    ProjectHost *project = project_host_new(folder, servers);
    if (!project) {
        fprintf(stderr, "wye-host: cannot read %s\n", folder);
        return 1;
    }
    Session *session = session_new(&(SessionConfig){.host = true,
                                                    .invitation = inv,
                                                    .name = name,
                                                    .root = project_host_root(project),
                                                    .ops = project_host_ops(project),
                                                    .link_fds = true,
                                                    .link_read_fd = in,
                                                    .link_write_fd = out});
    crypto_wipe(&inv, sizeof inv);
    project_host_publish(project, session);
    int code = serve(session, project, true);
    project_host_free(project);
    return code;
}

static int print_python_env(const char *folder, const char *interpreter, bool trusted) {
    char root[4096];
    if (!realpath(folder, root)) {
        fprintf(stderr, "wye-host: cannot read %s\n", folder);
        return 1;
    }
    PythonEnv env;
    python_env_detect_here(root, interpreter, trusted, &env);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    python_env_write(&w, &env);
    printf("%.*s\n", (int)out.len, (const char *)out.items);
    array_free(&out);
    return 0;
}

int main(int argc, char **argv) {
    const char *relay = NULL, *name = "host", *invite_file = NULL, *folder = NULL;
    const char *interpreter = NULL;
    long listen_port = 0;
    bool read_only = false, servers = true, stdio = false, python_env = false, trusted = false;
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
        } else if (!strcmp(argv[i], "--stdio")) {
            stdio = true;
        } else if (!strcmp(argv[i], "--python-env")) {
            python_env = true;
        } else if (!strcmp(argv[i], "--trusted")) {
            trusted = true;
        } else if (!strcmp(argv[i], "--interpreter") && i + 1 < argc) {
            interpreter = argv[++i];
        } else if (argv[i][0] != '-' && !folder) {
            folder = argv[i];
        } else {
            folder = NULL;
            break;
        }
    }
    if (!folder || listen_port < 0 || listen_port > 65535 ||
        (stdio && (relay || listen_port || invite_file)) ||
        (python_env && (stdio || relay || listen_port || invite_file)) ||
        ((trusted || interpreter) && !python_env)) {
        fprintf(stderr, "usage: wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] "
                        "[--read-only] [--no-servers] [--invite-file FILE] FOLDER\n"
                        "       wye-host --stdio [--no-servers] FOLDER\n"
                        "       wye-host --python-env [--trusted] [--interpreter PATH] FOLDER\n");
        return 2;
    }
    if (python_env) return print_python_env(folder, interpreter, trusted);
    if (stdio) return serve_stdio(folder, name, servers);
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
        // The mode given to open only counts for a new file: one that was there is closed too.
        bool ok = fd >= 0 && fchmod(fd, 0600) == 0 &&
                  write(fd, hosting.shown, strlen(hosting.shown)) > 0 && write(fd, "\n", 1) == 1;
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
    int code = serve(session, project, false);
    hosting_stop(&hosting);
    project_host_free(project);
    return code;
}
