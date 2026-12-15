// wye-gdb: the debug adapter for programs that gdb reaches through a gdb server (see
// debug/gdb_adapter.h). The editor starts it as it starts any other debug adapter, and
// talks to it on its standard input and output.
#include "debug/gdb_adapter.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc > 1) {
        bool help = !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h");
        fprintf(help ? stdout : stderr,
                "usage: wye-gdb\n"
                "A debug adapter that drives gdb: it speaks the Debug Adapter Protocol on its\n"
                "standard input and output. Wye starts it for the \"gdb-mi\" adapter.\n");
        return help ? 0 : 2;
    }
    return gdb_adapter_run(STDIN_FILENO, STDOUT_FILENO);
}
