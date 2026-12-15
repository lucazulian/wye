// A scripted gdb: it speaks the machine interface (GDB/MI) as gdb does when started with
// --interpreter=mi2, with a made-up target behind it, so that the adapter of
// debug/gdb_adapter.c can be tested without a board, a probe or an emulator.
//
// The target is a microcontroller running "prog.c", ten lines long, in the folder gdb was
// started in: main() is lines 1 to 5, and calls loop(), lines 6 to 10, which never returns
// (10 goes back to 6). With no breakpoint ahead the program spins at line 10 until it is
// interrupted. A breakpoint on any other file stays pending; one beyond line 10 is refused.
// Its memory has peripherals at 0x40000000 (every byte is the low byte of its address);
// 0x40001000 has 8 readable bytes and nothing after.
//
// Every command received is appended to "gdb.log" there, without its token. A file
// "gdb.mode" there changes the behaviour, with words:
//   refuse=N   the first N attempts to connect find nobody listening
//   sync       no command is read while the program runs; only Ctrl-C (SIGINT) stops it
//   exits      the program ends with code 3 instead of going from line 10 back to 6
//   dies       gdb ends in the middle of writing the program to the target
//   late       "*running" comes a while after the "^running" that answers a continue
#include "base/array.h"
#include "debug/gdbmi.h"

#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LAST_LINE 10
#define LOOP_LINE 6
#define MAX_BREAKS 64
#define MAX_WORDS 16

typedef struct Break {
    int number;
    int line; // 0: pending, on another file
    bool temporary;
} Break;

static char g_cwd[1024];
static FILE *g_log;
static int g_refuse;
static bool g_sync, g_exits, g_dies, g_late;
static bool g_connected, g_running, g_has_program;
static int g_line = 1;
static Break g_breaks[MAX_BREAKS];
static int g_break_count, g_next_break = 1, g_next_var = 1;
static volatile sig_atomic_t g_interrupted;

static void on_sigint(int sig) {
    (void)sig;
    g_interrupted = 1;
}

static void say(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    fputc('\n', stdout);
    fflush(stdout);
}

static void prompt(void) {
    say("(gdb) ");
}

// A stream record: the mark and a C string.
static void stream(char mark, const char *text) {
    ByteBuf out = {0};
    array_push(&out, (u8)mark);
    mi_quote(&out, str_from_cstr(text));
    say("%.*s", (int)out.len, (const char *)out.items);
    array_free(&out);
}

static void done(const char *token, const char *results) {
    say("%s^done%s%s", token, *results ? "," : "", results);
    prompt();
}

static void error(const char *token, const char *message) {
    ByteBuf out = {0};
    mi_quote(&out, str_from_cstr(message));
    char line[1200];
    snprintf(line, sizeof line, "%s\n", message);
    stream('&', line);
    say("%s^error,msg=%.*s", token, (int)out.len, (const char *)out.items);
    array_free(&out);
    prompt();
}

static const char *function_at(int line) {
    return line >= LOOP_LINE ? "loop" : "main";
}

static const char *frame(int line) {
    static char text[1400];
    snprintf(text, sizeof text,
             "frame={addr=\"0x%08x\",func=\"%s\",args=[],file=\"prog.c\","
             "fullname=\"%s/prog.c\",line=\"%d\",arch=\"armv6s-m\"}",
             0x10000000 + line * 4, function_at(line), g_cwd, line);
    return text;
}

static void stopped(const char *reason) {
    g_running = false;
    if (strstr(reason, "SIGINT")) {
        stream('~', "\nProgram");
        stream('~', " received signal SIGINT, Interrupt.\n");
    }
    say("*stopped,%s%s%s,thread-id=\"1\",stopped-threads=\"all\"", reason, *reason ? "," : "",
        frame(g_line));
    prompt();
}

static Break *break_at(int line) {
    for (int i = 0; i < g_break_count; i++)
        if (g_breaks[i].line == line) return &g_breaks[i];
    return NULL;
}

static void break_remove(int number) {
    for (int i = 0; i < g_break_count; i++) {
        if (g_breaks[i].number != number) continue;
        g_breaks[i] = g_breaks[--g_break_count];
        return;
    }
}

// The program goes on from where it stands, to the next breakpoint, or for good.
static void resume(const char *token) {
    say("%s^running", token);
    if (g_late) usleep(300000);
    say("*running,thread-id=\"all\"");
    prompt();
    g_running = true;
    g_interrupted = 0;
    for (int steps = 0; steps < 2 * LAST_LINE; steps++) {
        if (g_line == LAST_LINE && g_exits) {
            g_running = false;
            say("*stopped,reason=\"exited\",exit-code=\"03\"");
            prompt();
            return;
        }
        g_line = g_line == LAST_LINE ? LOOP_LINE : g_line + 1;
        if (g_line == 4) stream('@', "hello from the board\n");
        Break *b = break_at(g_line);
        if (!b) continue;
        char reason[160];
        snprintf(reason, sizeof reason, "reason=\"breakpoint-hit\",disp=\"%s\",bkptno=\"%d\"",
                 b->temporary ? "del" : "keep", b->number);
        if (b->temporary) break_remove(b->number);
        stopped(reason);
        return;
    }
    g_line = LAST_LINE; // spinning
}

static void step(const char *token) {
    say("%s^running", token);
    say("*running,thread-id=\"all\"");
    prompt();
    g_line = g_line == LAST_LINE ? LOOP_LINE : g_line + 1;
    stopped("reason=\"end-stepping-range\"");
}

// The words of a command: options and numbers as they are, C strings without their quotes.
static int split(char *line, char **words) {
    int count = 0;
    char *p = line;
    while (*p && count < MAX_WORDS) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (*p != '"') {
            words[count++] = p;
            while (*p && *p != ' ') p++;
            if (*p) *p++ = 0;
            continue;
        }
        char *out = ++p;
        words[count++] = out;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) {
                p++;
                *out++ = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
                p++;
            } else {
                *out++ = *p++;
            }
        }
        if (*p) p++;
        *out = 0;
    }
    return count;
}

static const char *word_after(char **words, int count, const char *option) {
    for (int i = 0; i + 1 < count; i++)
        if (!strcmp(words[i], option)) return words[i + 1];
    return NULL;
}

static bool has_word(char **words, int count, const char *word) {
    for (int i = 0; i < count; i++)
        if (!strcmp(words[i], word)) return true;
    return false;
}

static void break_insert(const char *token, char **words, int count) {
    const char *source = word_after(words, count, "--source");
    const char *line_text = word_after(words, count, "--line");
    bool temporary = has_word(words, count, "-t");
    const char *type = has_word(words, count, "-h") ? "hw breakpoint" : "breakpoint";
    int line = 0;
    char where[1200];
    if (source) {
        const char *name = strrchr(source, '/');
        name = name ? name + 1 : source;
        line = line_text ? atoi(line_text) : 0;
        snprintf(where, sizeof where, "-source %s -line %d", source, line);
        if (strcmp(name, "prog.c") != 0) {
            line = 0;
        } else if (line < 1 || line > LAST_LINE) {
            char message[200];
            snprintf(message, sizeof message, "No line %d in file \"prog.c\".", line);
            error(token, message);
            return;
        }
    } else {
        // A function: the last word.
        const char *function = count > 1 ? words[count - 1] : "";
        snprintf(where, sizeof where, "%s", function);
        line = !strcmp(function, "main") ? 2 : !strcmp(function, "loop") ? LOOP_LINE + 1 : 0;
    }
    if (g_break_count == MAX_BREAKS) {
        error(token, "Too many breakpoints.");
        return;
    }
    Break b = {g_next_break++, line, temporary};
    g_breaks[g_break_count++] = b;
    const char *disp = temporary ? "del" : "keep";
    if (line)
        say("%s^done,bkpt={number=\"%d\",type=\"%s\",disp=\"%s\",enabled=\"y\","
            "addr=\"0x%08x\",func=\"%s\",file=\"prog.c\",fullname=\"%s/prog.c\",line=\"%d\","
            "thread-groups=[\"i1\"],times=\"0\",original-location=\"%s\"}",
            token, b.number, type, disp, 0x10000000 + line * 4, function_at(line), g_cwd, line,
            where);
    else
        say("%s^done,bkpt={number=\"%d\",type=\"%s\",disp=\"%s\",enabled=\"y\","
            "addr=\"<PENDING>\",pending=\"%s\",times=\"0\",original-location=\"%s\"}",
            token, b.number, type, disp, where, where);
    prompt();
}

static void read_memory(const char *token, char **words, int count) {
    unsigned long long address = count > 1 ? strtoull(words[1], NULL, 0) : 0;
    unsigned long length = count > 2 ? strtoul(words[2], NULL, 0) : 0;
    unsigned long long end = address + length, limit = 0;
    if (address >= 0x40000000ull && address < 0x40001000ull) limit = 0x40001000ull;
    if (address >= 0x40001000ull && address < 0x40001008ull) limit = 0x40001008ull;
    if (!limit || !length || length > 4096) {
        char message[120];
        snprintf(message, sizeof message, "Unable to read memory at 0x%llx.", address);
        error(token, message);
        return;
    }
    // What can be read of it, as gdb does: the part before the first hole.
    if (end > limit) end = limit;
    char hex[2 * 4096 + 1];
    usize n = 0;
    for (unsigned long long at = address; at < end; at++)
        n += (usize)snprintf(hex + n, sizeof hex - n, "%02x", (unsigned)(at & 0xff));
    say("%s^done,memory=[{begin=\"0x%08llx\",offset=\"0x00000000\",end=\"0x%08llx\","
        "contents=\"%s\"}]",
        token, address, end, hex);
    prompt();
}

static void evaluate(const char *token, const char *expression) {
    char value[64] = "";
    if (!strcmp(expression, "counter"))
        snprintf(value, sizeof value, "%d", g_line);
    else if (!strcmp(expression, "counter * 2"))
        snprintf(value, sizeof value, "%d", g_line * 2);
    else if (!strcmp(expression, "state.x"))
        snprintf(value, sizeof value, "%d", g_line * 10);
    if (!*value) {
        char message[300];
        snprintf(message, sizeof message, "No symbol \"%.200s\" in current context.", expression);
        error(token, message);
        return;
    }
    say("%s^done,value=\"%s\"", token, value);
    prompt();
}

static void console_command(const char *token, const char *text) {
    if (!strcmp(text, "show endian")) {
        stream('~', "The target endianness is set automatically (currently little endian).\n");
        done(token, "");
    } else if (!strncmp(text, "monitor reset", 13)) {
        g_line = 1;
        stream('@', "target halted due to debug-request\n");
        done(token, "");
    } else if (!strcmp(text, "info line")) {
        char line[100];
        snprintf(line, sizeof line, "Line %d of \"prog.c\".\n", g_line);
        stream('~', line);
        done(token, "");
    } else if (!strcmp(text, "continue") || !strcmp(text, "c")) {
        resume(token);
    } else if (!strncmp(text, "set ", 4)) {
        done(token, "");
    } else {
        char message[300];
        char first[100];
        snprintf(first, sizeof first, "%s", text);
        first[strcspn(first, " ")] = 0;
        snprintf(message, sizeof message, "Undefined command: \"%s\".  Try \"help\".", first);
        error(token, message);
    }
}

static void variables(const char *token, char **words, int count) {
    const char *level = word_after(words, count, "--frame");
    if (level && atoi(level) >= 1) {
        done(token, "variables=[{name=\"argc\",arg=\"1\",type=\"int\",value=\"1\"}]");
        return;
    }
    char text[400];
    snprintf(text, sizeof text,
             "variables=[{name=\"counter\",type=\"int\",value=\"%d\"},"
             "{name=\"state\",type=\"struct state\"},"
             "{name=\"name\",type=\"const char *\",value=\"0x20000010 \\\"led\\\"\"}]",
             g_line);
    done(token, text);
}

static void children(const char *token, const char *name) {
    char text[600];
    if (!strcmp(name + strcspn(name, "."), ".inner"))
        snprintf(text, sizeof text,
                 "numchild=\"1\",children=[child={name=\"%s.deep\",exp=\"deep\",numchild=\"0\","
                 "value=\"7\",type=\"int\",thread-id=\"1\"}],has_more=\"0\"",
                 name);
    else if (!strchr(name, '.'))
        snprintf(text, sizeof text,
                 "numchild=\"2\",children=[child={name=\"%s.x\",exp=\"x\",numchild=\"0\","
                 "value=\"%d\",type=\"int\",thread-id=\"1\"},child={name=\"%s.inner\","
                 "exp=\"inner\",numchild=\"1\",value=\"{...}\",type=\"struct inner\","
                 "thread-id=\"1\"}],has_more=\"0\"",
                 name, g_line * 10, name);
    else
        snprintf(text, sizeof text, "numchild=\"0\",has_more=\"0\"");
    done(token, text);
}

static void download(const char *token) {
    say("+download,{section=\".text\",section-size=\"800\",total-size=\"1000\"}");
    say("+download,{section=\".text\",section-sent=\"400\",section-size=\"800\","
        "total-sent=\"400\",total-size=\"1000\"}");
    if (g_dies) exit(1);
    say("+download,{section=\".data\",section-size=\"200\",total-size=\"1000\"}");
    g_line = 1;
    done(token, "address=\"0x10000000\",load-size=\"1000\",transfer-rate=\"8000\","
                "write-rate=\"500\"");
}

static void handle(char *line) {
    // The token, then the command.
    char token[24] = "";
    usize digits = strspn(line, "0123456789");
    snprintf(token, sizeof token, "%.*s", (int)MIN(digits, sizeof token - 1), line);
    char *command = line + digits;
    if (g_log) {
        fprintf(g_log, "%s\n", command);
        fflush(g_log);
    }
    char *words[MAX_WORDS];
    int count = split(command, words);
    if (!count) {
        prompt();
        return;
    }
    const char *name = words[0];
    if (!strcmp(name, "-gdb-exit")) {
        say("%s^exit", token);
        exit(0);
    }
    if (g_running) {
        if (!strcmp(name, "-exec-interrupt")) {
            done(token, "");
            g_line = LAST_LINE;
            stopped("reason=\"signal-received\",signal-name=\"SIGINT\","
                    "signal-meaning=\"Interrupt\"");
        } else if (!strcmp(name, "-thread-info")) {
            done(token, "threads=[{id=\"1\",target-id=\"Remote target\",state=\"running\"}],"
                        "current-thread-id=\"1\"");
        } else {
            error(token, "Cannot execute this command while the target is running.\n"
                         "Use the \"interrupt\" command to stop the target\n"
                         "and then try again.");
        }
        return;
    }
    if (!strcmp(name, "-gdb-set")) {
        done(token, "");
    } else if (!strcmp(name, "-file-exec-and-symbols")) {
        if (count < 2 || access(words[1], R_OK) != 0) {
            char message[1200];
            snprintf(message, sizeof message, "%s: No such file or directory.",
                     count > 1 ? words[1] : "");
            error(token, message);
            return;
        }
        g_has_program = true;
        done(token, "");
    } else if (!strcmp(name, "-target-select")) {
        const char *where = count > 2 ? words[2] : "";
        if (g_refuse > 0) {
            g_refuse--;
            char message[300];
            snprintf(message, sizeof message, "%.200s: Connection refused.", where);
            error(token, message);
            return;
        }
        g_connected = true;
        say("=thread-group-started,id=\"i1\",pid=\"42000\"");
        say("=thread-created,id=\"1\",group-id=\"i1\"");
        say("*stopped,frame={addr=\"0x10000004\",func=\"??\",args=[]},thread-id=\"1\","
            "stopped-threads=\"all\"");
        say("%s^connected", token);
        prompt();
    } else if (!g_connected && strncmp(name, "-interpreter-exec", 17) != 0) {
        error(token, "The program is not being run.");
    } else if (!strcmp(name, "-target-download")) {
        if (!g_has_program)
            error(token, "No executable file specified.");
        else
            download(token);
    } else if (!strcmp(name, "-target-detach")) {
        say("=thread-group-exited,id=\"i1\"");
        g_connected = false;
        done(token, "");
    } else if (!strcmp(name, "-break-insert")) {
        break_insert(token, words, count);
    } else if (!strcmp(name, "-break-delete")) {
        for (int i = 1; i < count; i++) break_remove(atoi(words[i]));
        done(token, "");
    } else if (!strcmp(name, "-exec-continue")) {
        resume(token);
    } else if (!strcmp(name, "-exec-next") || !strcmp(name, "-exec-step")) {
        step(token);
    } else if (!strcmp(name, "-exec-finish")) {
        if (g_line < LOOP_LINE) {
            error(token, "\"finish\" not meaningful in the outermost frame.");
            return;
        }
        say("%s^running", token);
        say("*running,thread-id=\"all\"");
        prompt();
        g_line = 5;
        stopped("reason=\"function-finished\"");
    } else if (!strcmp(name, "-exec-interrupt")) {
        done(token, "");
    } else if (!strcmp(name, "-thread-info")) {
        char text[1600];
        snprintf(text, sizeof text,
                 "threads=[{id=\"1\",target-id=\"Remote target\",%s,state=\"stopped\"}],"
                 "current-thread-id=\"1\"",
                 frame(g_line));
        done(token, text);
    } else if (!strcmp(name, "-stack-list-frames")) {
        char text[4000];
        usize n = (usize)snprintf(text, sizeof text,
                                  "stack=[frame={level=\"0\",addr=\"0x%08x\",func=\"%s\","
                                  "file=\"prog.c\",fullname=\"%s/prog.c\",line=\"%d\","
                                  "arch=\"armv6s-m\"}",
                                  0x10000000 + g_line * 4, function_at(g_line), g_cwd, g_line);
        if (g_line >= LOOP_LINE)
            n += (usize)snprintf(text + n, sizeof text - n,
                                 ",frame={level=\"1\",addr=\"0x10000014\",func=\"main\","
                                 "file=\"prog.c\",fullname=\"%s/prog.c\",line=\"5\","
                                 "arch=\"armv6s-m\"}",
                                 g_cwd);
        snprintf(text + n, sizeof text - n,
                 ",frame={level=\"%d\",addr=\"0x000001aa\",func=\"??\",arch=\"armv6s-m\"}]",
                 g_line >= LOOP_LINE ? 2 : 1);
        done(token, text);
    } else if (!strcmp(name, "-stack-list-variables")) {
        variables(token, words, count);
    } else if (!strcmp(name, "-var-create")) {
        char text[200];
        snprintf(text, sizeof text,
                 "name=\"var%d\",numchild=\"2\",value=\"{...}\",type=\"struct state\","
                 "thread-id=\"1\",has_more=\"0\"",
                 g_next_var++);
        done(token, text);
    } else if (!strcmp(name, "-var-list-children")) {
        children(token, count > 2 ? words[2] : "");
    } else if (!strcmp(name, "-var-delete")) {
        done(token, "ndeleted=\"3\"");
    } else if (!strcmp(name, "-data-list-register-names")) {
        done(token, "register-names=[\"r0\",\"r1\",\"\",\"sp\",\"pc\"]");
    } else if (!strcmp(name, "-data-list-register-values")) {
        char text[300];
        snprintf(text, sizeof text,
                 "register-values=[{number=\"0\",value=\"0x%x\"},{number=\"1\",value=\"0x2\"},"
                 "{number=\"3\",value=\"0x20001000\"},{number=\"4\",value=\"0x%08x\"}]",
                 g_line, 0x10000000 + g_line * 4);
        done(token, text);
    } else if (!strcmp(name, "-data-read-memory-bytes")) {
        read_memory(token, words, count);
    } else if (!strcmp(name, "-data-evaluate-expression")) {
        evaluate(token, count > 1 ? words[count - 1] : "");
    } else if (!strcmp(name, "-interpreter-exec")) {
        console_command(token, count > 2 ? words[2] : "");
    } else {
        char message[200];
        snprintf(message, sizeof message, "Undefined MI command: %.100s", name + 1);
        error(token, message);
    }
}

static void read_mode(void) {
    FILE *f = fopen("gdb.mode", "r");
    if (!f) return;
    char word[64];
    while (fscanf(f, "%63s", word) == 1) {
        if (!strncmp(word, "refuse=", 7)) g_refuse = atoi(word + 7);
        if (!strcmp(word, "sync")) g_sync = true;
        if (!strcmp(word, "exits")) g_exits = true;
        if (!strcmp(word, "dies")) g_dies = true;
        if (!strcmp(word, "late")) g_late = true;
    }
    fclose(f);
}

int main(void) {
    if (!getcwd(g_cwd, sizeof g_cwd)) return 1;
    read_mode();
    g_log = fopen("gdb.log", "a");
    struct sigaction sa = {.sa_handler = on_sigint};
    sigaction(SIGINT, &sa, NULL);
    say("=thread-group-added,id=\"i1\"");
    prompt();
    static char buffer[65536];
    usize len = 0;
    for (;;) {
        if (g_running && g_interrupted) {
            g_interrupted = 0;
            g_line = LAST_LINE;
            stopped("reason=\"signal-received\",signal-name=\"SIGINT\","
                    "signal-meaning=\"Interrupt\"");
        }
        g_interrupted = 0;
        // What follows a command that set the program going waits for it to stop, when this
        // gdb cannot listen meanwhile: as it would in gdb's own queue.
        while (!(g_sync && g_running)) {
            char *nl = memchr(buffer, '\n', len);
            if (!nl) break;
            *nl = 0;
            usize used = (usize)(nl - buffer) + 1;
            static char line[65536];
            memcpy(line, buffer, used);
            memmove(buffer, buffer + used, len - used);
            len -= used;
            handle(line);
        }
        if (g_sync && g_running) {
            poll(NULL, 0, 20);
            continue;
        }
        struct pollfd fd = {.fd = STDIN_FILENO, .events = POLLIN};
        if (poll(&fd, 1, 50) <= 0) continue;
        ssize_t n = read(STDIN_FILENO, buffer + len, sizeof buffer - 1 - len);
        if (n <= 0) return 0;
        len += (usize)n;
        if (len == sizeof buffer - 1) return 1;
    }
}
