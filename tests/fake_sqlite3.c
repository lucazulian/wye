// A stand-in for the sqlite3 program, for the tests (CI images may not have it).
//
//   fake_sqlite3 [-safe] [-batch] [-init FILE] [-readonly] DATABASE
//
// Reads statements on stdin as sqlite3 3.51 does from a pipe: a line starting with '.' when
// no statement is being read is a dot-command (.mode, .headers, .changes, .timeout, .print,
// .quit; others are refused as safe mode does, and end the program), anything else is SQL up
// to a line ending with ';'. In quote mode with headers it answers, by what the statement
// holds:
//
//   select sqlite_version()    3.51.0
//   SELECT n FROM numbers      1200 rows
//   select * from things       NULL, a blob, a real written with 17 digits, a string with
//                              newlines and a line that looks like a marker, unistr() and
//                              replace() forms
//   select args                one row per argument the program was given
//   SELEC                      Parse error near line N, with its two lines of context
//   missing_table              Parse error: no such table
//   select sleep               nothing, until SIGINT: "interrupted", then the program ends
//   select 'bye'               the header, then the program ends
//   insert                     2 changes; update and delete 1; a write with -readonly is
//                              refused (attempt to write a readonly database)
//   duplicate                  Runtime error: UNIQUE constraint failed (19)
//   begin, commit, rollback    nothing but the count of changes, as other statements
//   anything else              one row 1
//
// A database whose name holds "unopenable" fails at the first statement and ends the program.
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static volatile sig_atomic_t g_interrupted;
static bool g_readonly, g_unopenable;
static long g_changes, g_total;
static int g_argc;
static char **g_argv;

static void on_sigint(int sig) {
    (void)sig;
    g_interrupted = 1;
}

static bool has(const char *sql, const char *what) {
    return strcasestr(sql, what) != NULL;
}

static void changes(void) {
    printf("changes: %ld   total_changes: %ld\n", g_changes, g_total);
}

static void wrote(long n) {
    g_changes = n;
    g_total += n;
    changes();
}

static void statement(const char *sql, int line) {
    if (g_unopenable) {
        fprintf(stderr, "Error: unable to open database \"x\": unable to open database file\n");
        fflush(stdout);
        exit(1);
    }
    bool writes =
        has(sql, "insert") || has(sql, "update") || has(sql, "delete") || has(sql, "create");
    if (has(sql, "SELEC ") || !strncasecmp(sql, "SELEC\n", 6)) {
        fprintf(stderr, "Parse error near line %d: near \"SELEC\": syntax error\n", line);
        fprintf(stderr, "  SELEC 1\n  ^--- error here\n");
    } else if (has(sql, "missing_table")) {
        fprintf(stderr, "Parse error near line %d: no such table: missing_table\n", line);
    } else if (has(sql, "duplicate")) {
        fprintf(stderr, "Runtime error near line %d: UNIQUE constraint failed: t.a (19)\n", line);
    } else if (writes && g_readonly) {
        fprintf(stderr, "Runtime error near line %d: attempt to write a readonly database (8)\n",
                line);
    } else if (has(sql, "sqlite_version()")) {
        printf("'sqlite_version()'\n'3.51.0'\n");
        changes();
    } else if (has(sql, "from numbers")) {
        printf("'n'\n");
        for (int i = 1; i <= 1200; i++) printf("%d\n", i);
        changes();
    } else if (has(sql, "from things")) {
        printf("'id','v','r','b'\n");
        printf("1,NULL,0.1000000000000000055,X'00FF'\n");
        printf("2,'two\n@@wye-0-1\n''quoted''',1e999,NULL\n");
        printf("3,unistr('tab\\u0009cr\\u000d'),-2.5,NULL\n");
        printf("4,replace('a\\nb','\\n',char(10)),3.0,NULL\n");
        changes();
    } else if (has(sql, "select args")) {
        printf("'arg'\n");
        for (int i = 1; i < g_argc; i++) printf("'%s'\n", g_argv[i]);
        changes();
    } else if (has(sql, "select sleep")) {
        fflush(stdout);
        while (!g_interrupted) usleep(10000);
        fprintf(stderr, "Runtime error near line %d: interrupted (9)\n", line);
        fprintf(stderr, "Program interrupted.\n");
        exit(0);
    } else if (has(sql, "select 'bye'")) {
        printf("'''bye'''\n");
        fflush(stdout);
        exit(0);
    } else if (has(sql, "insert")) {
        wrote(2);
    } else if (has(sql, "update") || has(sql, "delete")) {
        wrote(1);
    } else if (has(sql, "create") || has(sql, "begin") || has(sql, "commit") ||
               has(sql, "rollback")) {
        changes();
    } else {
        printf("'1'\n1\n");
        changes();
    }
}

int main(int argc, char **argv) {
    g_argc = argc;
    g_argv = argv;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-readonly")) g_readonly = true;
        if (strstr(argv[i], "unopenable")) g_unopenable = true;
    }
    signal(SIGINT, on_sigint);
    char line[65536];
    char sql[1 << 20];
    size_t sql_len = 0;
    int n = 0, first = 0;
    while (fgets(line, sizeof line, stdin)) {
        n++;
        if (!sql_len && line[0] == '.') {
            if (!strncmp(line, ".print ", 7)) {
                fputs(line + 7, stdout);
            } else if (!strncmp(line, ".quit", 5)) {
                break;
            } else if (strncmp(line, ".mode", 5) && strncmp(line, ".headers", 8) &&
                       strncmp(line, ".changes", 8) && strncmp(line, ".timeout", 8)) {
                fprintf(stderr, "line %d: cannot run %.*s in safe mode\n", n,
                        (int)strcspn(line, " \n"), line);
                exit(1);
            }
            fflush(stdout);
            continue;
        }
        if (!sql_len) first = n;
        size_t len = strlen(line);
        if (sql_len + len >= sizeof sql) return 2;
        memcpy(sql + sql_len, line, len);
        sql_len += len;
        sql[sql_len] = 0;
        // A statement ends with a ';' at the end of a line (enough for what the tests send).
        size_t end = sql_len;
        while (end && (sql[end - 1] == '\n' || sql[end - 1] == ' ')) end--;
        if (end && sql[end - 1] == ';') {
            statement(sql, first);
            fflush(stdout);
            sql_len = 0;
        }
    }
    return 0;
}
