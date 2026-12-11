// ssh and docker for the tests of remote projects: the "remote" machine is this one.
//
//   fake_remote [-T|-t] [-o OPTION]... [-p PORT] [-l USER] -- HOST COMMAND
//       as ssh: runs COMMAND with /bin/sh -c, as ssh hands it to the far side's shell
//   fake_remote exec [-i|-it|-t] [-w DIR] CONTAINER PROGRAM [ARG]...
//       as docker exec: runs PROGRAM with its arguments
//
// A HOST or CONTAINER named "unreachable" fails as ssh does when nothing answers: a line on
// stderr and exit status 255. With WYE_FAKE_REMOTE_LOG set, the arguments are appended to that
// file, one per line, followed by an empty line, so that tests can check what was asked.
#include "base/base.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void log_args(int argc, char **argv) {
    const char *path = getenv("WYE_FAKE_REMOTE_LOG");
    if (!path || !*path) return;
    FILE *f = fopen(path, "a");
    if (!f) return;
    for (int i = 1; i < argc; i++) fprintf(f, "%s\n", argv[i]);
    fprintf(f, "\n");
    fclose(f);
}

static int unreachable(const char *host) {
    fprintf(stderr, "ssh: connect to host %s port 22: Connection refused\n", host);
    return 255;
}

int main(int argc, char **argv) {
    log_args(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "exec")) {
        int i = 2;
        for (; i < argc && argv[i][0] == '-'; i++)
            if (!strcmp(argv[i], "-w") && i + 1 < argc && chdir(argv[++i]) != 0) return 126;
        if (i + 1 >= argc) {
            fprintf(stderr, "fake_remote: exec CONTAINER PROGRAM\n");
            return 2;
        }
        if (!strcmp(argv[i], "unreachable")) {
            fprintf(stderr, "Error response from daemon: No such container: unreachable\n");
            return 1;
        }
        execvp(argv[i + 1], argv + i + 1);
        perror("fake_remote");
        return 127;
    }
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "-o") || !strcmp(argv[i], "-p") || !strcmp(argv[i], "-l")) i++;
    }
    if (i + 1 >= argc) {
        fprintf(stderr, "usage: fake_remote [options] -- HOST COMMAND\n");
        return 255;
    }
    if (!strcmp(argv[i], "unreachable")) return unreachable(argv[i]);
    // ssh joins what follows the host with spaces and gives it to the far side's shell.
    usize len = 1;
    for (int k = i + 1; k < argc; k++) len += strlen(argv[k]) + 1;
    char *command = calloc(1, len);
    if (!command) return 255;
    for (int k = i + 1; k < argc; k++) {
        if (k > i + 1) strcat(command, " ");
        strcat(command, argv[k]);
    }
    execl("/bin/sh", "sh", "-c", command, (char *)NULL);
    perror("fake_remote");
    return 255;
}
