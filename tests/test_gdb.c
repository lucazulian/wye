// Debugging through gdb: the records of its machine interface, and the adapter
// (debug/gdb_adapter.c, run as the real wye-gdb) between the debug client and tests/fake_gdb.c,
// which stands for gdb, a probe and a board.
#include "test.h"

#include "debug/dap.h"
#include "debug/gdbmi.h"
#include "platform/os.h"
#include "platform/process.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- the records ---------------------------------------------------------------------

TEST(gdbmi_reads_a_result_with_its_token) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(mi_parse(a,
                   S("3^done,bkpt={number=\"1\",type=\"breakpoint\",addr=\"0x00008026\","
                     "func=\"main\",file=\"prog.c\",fullname=\"/tmp/a b/prog.c\",line=\"7\","
                     "thread-groups=[\"i1\"],times=\"0\"}"),
                   &r));
    CHECK_EQ(r.kind, MI_RESULT);
    CHECK_EQ(r.token, 3);
    CHECK_STR(r.klass, S("done"));
    const MiValue *bkpt = mi_get(&r.results, "bkpt");
    CHECK(bkpt && bkpt->type == MI_TUPLE);
    CHECK_STR(mi_text(bkpt, "fullname"), S("/tmp/a b/prog.c"));
    CHECK_EQ(mi_int(mi_get(bkpt, "line"), 0), 7);
    CHECK_EQ(mi_int(mi_get(bkpt, "addr"), 0), 0x8026);
    CHECK_EQ(mi_int(mi_get(bkpt, "func"), -5), -5);
    CHECK_EQ(mi_int(mi_get(bkpt, "nothing"), 9), 9);
    const MiValue *groups = mi_get(bkpt, "thread-groups");
    CHECK(groups && groups->type == MI_LIST && groups->count == 1);
    CHECK_STR(mi_str(groups->items[0], S("")), S("i1"));
    CHECK(!mi_get(groups->items[0], "x"));
    CHECK_STR(mi_text(bkpt, "thread-groups"), S("")); // not a string
    arena_free(a);
}

TEST(gdbmi_reads_every_kind_of_record) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(mi_parse(a, S("(gdb) "), &r));
    CHECK_EQ(r.kind, MI_PROMPT);
    CHECK(mi_parse(a, S("*stopped,reason=\"breakpoint-hit\",thread-id=\"1\"\r"), &r));
    CHECK_EQ(r.kind, MI_EXEC);
    CHECK_EQ(r.token, -1);
    CHECK_STR(r.klass, S("stopped"));
    CHECK_STR(mi_text(&r.results, "reason"), S("breakpoint-hit"));
    CHECK(mi_parse(a, S("=thread-group-added,id=\"i1\""), &r));
    CHECK_EQ(r.kind, MI_NOTIFY);
    CHECK_STR(r.klass, S("thread-group-added"));
    CHECK(mi_parse(a, S("+download,{section=\".text\",section-size=\"6668\"}"), &r));
    CHECK_EQ(r.kind, MI_STATUS);
    CHECK_EQ(r.results.count, 1);
    CHECK_STR(mi_text(r.results.items[0], "section"), S(".text"));
    CHECK(mi_parse(a, S("~\"a \\\"quoted\\\" line\\n\""), &r));
    CHECK_EQ(r.kind, MI_CONSOLE);
    CHECK_STR(r.text, S("a \"quoted\" line\n"));
    CHECK(mi_parse(a, S("@\"tab\\there \\303\\250\""), &r));
    CHECK_EQ(r.kind, MI_TARGET);
    CHECK_STR(r.text, S("tab\there \xc3\xa8"));
    CHECK(mi_parse(a, S("&\"warning: x\\n\""), &r));
    CHECK_EQ(r.kind, MI_LOG);
    CHECK(mi_parse(a, S("12^error,msg=\"Undefined command: \\\"nonsense\\\".  Try \\\"help\\\".\""),
                   &r));
    CHECK_STR(r.klass, S("error"));
    CHECK_STR(mi_text(&r.results, "msg"), S("Undefined command: \"nonsense\".  Try \"help\"."));
    CHECK(mi_parse(a, S("7^done,threads=[]"), &r));
    CHECK_EQ(mi_get(&r.results, "threads")->count, 0);
    CHECK(mi_parse(a, S("^done,stack=[frame={level=\"0\"},frame={level=\"1\"}]"), &r));
    const MiValue *stack = mi_get(&r.results, "stack");
    CHECK_EQ(stack->count, 2);
    CHECK_STR(stack->items[1]->name, S("frame"));
    CHECK_EQ(mi_int(mi_get(stack->items[1], "level"), -1), 1);
    arena_free(a);
}

TEST(gdbmi_takes_what_is_not_a_record_as_the_programs_output) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(mi_parse(a, S("hello from the program"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    CHECK_STR(r.text, S("hello from the program"));
    // A line of the program that happens to start with a mark of gdb's.
    CHECK(mi_parse(a, S("~ about 3 volts"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    CHECK(mi_parse(a, S("~\"text\" and more"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    CHECK(mi_parse(a, S("*** warning ***"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    CHECK(mi_parse(a, S(""), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    arena_free(a);
}

TEST(gdbmi_refuses_a_result_that_does_not_parse) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(!mi_parse(a, S("4^done,value="), &r));
    CHECK(!mi_parse(a, S("4^done,value=\"unterminated"), &r));
    CHECK(!mi_parse(a, S("4^done,x={a=\"1\""), &r));
    CHECK(!mi_parse(a, S("4^done,x=[\"1\",]"), &r));
    CHECK(!mi_parse(a, S("4^done;x=\"1\""), &r));
    CHECK(!mi_parse(a, S("4^"), &r));
    // Deeper than any record of gdb's.
    ByteBuf deep = {0};
    array_append(&deep, (const u8 *)"^done,x=", 8);
    for (int i = 0; i < MI_MAX_DEPTH + 8; i++) array_push(&deep, (u8)'[');
    for (int i = 0; i < MI_MAX_DEPTH + 8; i++) array_push(&deep, (u8)']');
    CHECK(!mi_parse(a, (Str){(const char *)deep.items, deep.len}, &r));
    array_free(&deep);
    arena_free(a);
}

TEST(gdbmi_numbers) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(mi_parse(a,
                   S("^done,a=\"42\",b=\"0x2A\",c=\"-7\",d=\"0x\",e=\"12z\",f=\"\","
                     "g=\"9223372036854775807\",h=\"9223372036854775808\",i=\"0xffffffff\""),
                   &r));
    CHECK_EQ(mi_int(mi_get(&r.results, "a"), 0), 42);
    CHECK_EQ(mi_int(mi_get(&r.results, "b"), 0), 42);
    CHECK_EQ(mi_int(mi_get(&r.results, "c"), 0), -7);
    CHECK_EQ(mi_int(mi_get(&r.results, "d"), 5), 5);
    CHECK_EQ(mi_int(mi_get(&r.results, "e"), 5), 5);
    CHECK_EQ(mi_int(mi_get(&r.results, "f"), 5), 5);
    CHECK_EQ(mi_int(mi_get(&r.results, "g"), 5), INT64_MAX);
    CHECK_EQ(mi_int(mi_get(&r.results, "h"), 5), 5);
    CHECK_EQ(mi_int(mi_get(&r.results, "i"), 5), 0xffffffffll);
    CHECK_EQ(mi_int(NULL, 5), 5);
    arena_free(a);
}

// What mutation testing found unpinned in the reader of records.

static i64 number(Arena *a, const char *text, i64 fallback) {
    MiRecord r;
    if (!mi_parse(a, str_fmt(a, "^done,v=\"%s\"", text), &r)) return fallback - 1;
    return mi_int(mi_get(&r.results, "v"), fallback);
}

TEST(gdbmi_numbers_to_their_ends) {
    Arena *a = arena_new(0);
    CHECK_EQ(number(a, "0X2a", 0), 42);
    CHECK_EQ(number(a, "-0x10", 0), -16);
    CHECK_EQ(number(a, "0xa", 0), 10);
    CHECK_EQ(number(a, "0xA", 0), 10);
    CHECK_EQ(number(a, "0xf", 0), 15);
    CHECK_EQ(number(a, "0xF", 0), 15);
    CHECK_EQ(number(a, "0x9", 0), 9);
    CHECK_EQ(number(a, "9", 0), 9);
    CHECK_EQ(number(a, "0", 5), 0);
    CHECK_EQ(number(a, "00000000000000000012", 5), 12); // twenty characters are still read
    // Letters are digits in hexadecimal alone; what is past them is no number.
    CHECK_EQ(number(a, "1f", 5), 5);
    CHECK_EQ(number(a, "1F", 5), 5);
    CHECK_EQ(number(a, "0xg", 5), 5);
    CHECK_EQ(number(a, "0xG", 5), 5);
    CHECK_EQ(number(a, "0x`", 5), 5);
    CHECK_EQ(number(a, "0x@", 5), 5);
    CHECK_EQ(number(a, "1/", 5), 5);
    CHECK_EQ(number(a, "1:", 5), 5);
    CHECK_EQ(number(a, "-", 5), 5);
    CHECK_EQ(number(a, "-0x", 5), 5);
    CHECK_EQ(number(a, "000000000000000000012", 5), 5); // longer than any number of gdb's
    CHECK_EQ(number(a, "0x8000000000000000", 5), 5);
    CHECK_EQ(number(a, "0x7fffffffffffffff", 5), INT64_MAX);
    // What is not there, or is not text, is no number either.
    CHECK_EQ(mi_int(NULL, 5), 5);
    CHECK(mi_get(NULL, "v") == NULL);
    MiRecord r;
    CHECK(mi_parse(a, S("^done,v={n=\"1\"},s=\"text\""), &r));
    CHECK_EQ(mi_int(mi_get(&r.results, "v"), 5), 5);
    CHECK(mi_get(mi_get(&r.results, "s"), "n") == NULL);
    CHECK(mi_get(&r.results, "missing") == NULL);
    arena_free(a);
}

TEST(gdbmi_reads_every_escape_gdb_writes) {
    Arena *a = arena_new(0);
    MiRecord r;
    CHECK(mi_parse(a, S("~\"\\a\\b\\f\\v\\e\\n\\t\\r\\101\\7\\0\\377\\1234\\q\\\\\\\"\""), &r));
    CHECK_EQ(r.kind, MI_CONSOLE);
    CHECK_STR(r.text, S("\a\b\f\v\x1b\n\t\r"
                        "A\x07\x00\xff"
                        "S4q\\\""));
    arena_free(a);
}

TEST(gdbmi_tells_a_stream_record_from_the_programs_own_line) {
    Arena *a = arena_new(0);
    MiRecord r;
    // A mark with nothing after it, and one with a token before it, are the program's.
    const char *own[] = {"~", "@", "&", "0~\"x\"", "5&\"x\"", "~\"x", "~\"x\\"};
    for (usize i = 0; i < ARRAY_LEN(own); i++) {
        CHECK(mi_parse(a, str_from_cstr(own[i]), &r));
        CHECK_EQ(r.kind, MI_OTHER);
        CHECK_EQ(r.token, -1);
        CHECK_STR(r.text, str_from_cstr(own[i]));
    }
    CHECK(mi_parse(a, S("hello\r\n"), &r));
    CHECK_EQ(r.token, -1);
    CHECK_STR(r.text, S("hello"));
    // A token is at most eighteen digits; a longer run of them is not one.
    CHECK(mi_parse(a, S("123456789012345678^done"), &r));
    CHECK_EQ(r.kind, MI_RESULT);
    CHECK(r.token == 123456789012345678);
    CHECK(mi_parse(a, S("1234567890123456789^done"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    CHECK(mi_parse(a, S("0^done"), &r));
    CHECK_EQ(r.token, 0);
    CHECK(mi_parse(a, S("105^done"), &r));
    CHECK_EQ(r.token, 105);
    // A record of gdb's own without a class is none, but only a result is refused.
    CHECK(!mi_parse(a, S("^"), &r));
    CHECK(mi_parse(a, S("*"), &r));
    CHECK_EQ(r.kind, MI_OTHER);
    arena_free(a);
}

TEST(gdbmi_bounds_the_values_of_a_record) {
    Arena *a = arena_new(0);
    MiRecord r;
    // One result that is a list: the list counts, and each of its items.
    for (int over = 0; over < 2; over++) {
        ByteBuf b = {0};
        array_append(&b, (const u8 *)"^done,x=[", 9);
        usize items = (usize)MI_MAX_VALUES - 1 + (usize)over;
        for (usize i = 0; i < items; i++) {
            usize len = i + 1 < items ? 4 : 3; // the last one without its comma
            array_append(&b, (const u8 *)"\"1\",", len);
        }
        array_push(&b, (u8)']');
        bool ok = mi_parse(a, (Str){(const char *)b.items, b.len}, &r);
        CHECK(ok == !over);
        if (ok) CHECK_EQ(mi_get(&r.results, "x")->count, items);
        array_free(&b);
    }
    // And so do results at the top.
    for (int over = 0; over < 2; over++) {
        ByteBuf b = {0};
        array_append(&b, (const u8 *)"^done", 5);
        usize items = (usize)MI_MAX_VALUES + (usize)over;
        for (usize i = 0; i < items; i++) array_append(&b, (const u8 *)",a=\"1\"", 6);
        CHECK(mi_parse(a, (Str){(const char *)b.items, b.len}, &r) == !over);
        array_free(&b);
    }
    arena_free(a);
}

TEST(gdbmi_quotes_a_delete_character_too) {
    ByteBuf b = {0};
    mi_quote(&b, S("a\x7f\x01\x1f ~\x80"));
    CHECK_STR(((Str){(const char *)b.items, b.len}), S("\"a\\177\\001\\037 ~\x80\""));
    array_free(&b);
}

TEST(gdbmi_quotes_what_a_command_line_cannot_hold) {
    ByteBuf out = {0};
    mi_quote(&out, S("a \"b\" \\ c\nd\te\rf\x01g"));
    CHECK_STR(((Str){(const char *)out.items, out.len}),
              S("\"a \\\"b\\\" \\\\ c\\nd\\te\\rf\\001g\""));
    // And gdb's reader gives the same text back.
    Arena *a = arena_new(0);
    ByteBuf line = {0};
    array_push(&line, (u8)'~');
    array_append(&line, out.items, out.len);
    MiRecord r;
    CHECK(mi_parse(a, (Str){(const char *)line.items, line.len}, &r));
    CHECK_STR(r.text, S("a \"b\" \\ c\nd\te\rf\x01g"));
    array_free(&line);
    array_free(&out);
    arena_free(a);
}

// --- the adapter ---------------------------------------------------------------------

static const char k_svd[] =
    "<?xml version=\"1.0\"?>\n<device><name>FAKE</name><size>32</size>"
    "<access>read-write</access><peripherals>"
    "<peripheral><name>TIMER</name><baseAddress>0x40000000</baseAddress><registers>"
    "<register><name>CTRL</name><addressOffset>0</addressOffset><fields>"
    "<field><name>ENABLE</name><bitOffset>0</bitOffset><bitWidth>1</bitWidth></field>"
    "<field><name>DIV</name><bitOffset>8</bitOffset><bitWidth>8</bitWidth></field>"
    "</fields></register>"
    "<register><name>COUNT</name><addressOffset>4</addressOffset></register>"
    "<register><name>CLEAR</name><addressOffset>8</addressOffset><access>write-only</access>"
    "</register>"
    "<register><name>FIFO</name><addressOffset>0xc</addressOffset>"
    "<readAction>modifyExternal</readAction></register>"
    "<register><name>STATUS</name><addressOffset>0x10</addressOffset><size>8</size></register>"
    "</registers></peripheral>"
    "<peripheral><name>EDGE</name><baseAddress>0x40001000</baseAddress><registers>"
    "<register><name>A</name><addressOffset>0</addressOffset></register>"
    "<register><name>B</name><addressOffset>4</addressOffset></register>"
    "<register><name>C</name><addressOffset>8</addressOffset></register>"
    "</registers></peripheral>"
    "<peripheral><name>VOID</name><baseAddress>0x40002000</baseAddress><registers>"
    "<register><name>X</name><addressOffset>0</addressOffset></register>"
    "</registers></peripheral>"
    "</peripherals></device>\n";

typedef struct Fixture {
    DapSession *s;
    Arena *arena;
    char dir[64];
    char source[96]; // the program's source file, where breakpoints go
    ByteBuf out;     // everything the host was given to show
    u32 answers;
    bool answer_ok;
    char answer[512];
} Fixture;

static void on_output(void *user, const char *category, Str text) {
    Fixture *f = user;
    array_append(&f->out, (const u8 *)category, strlen(category));
    array_push(&f->out, ':');
    array_append(&f->out, (const u8 *)text.ptr, text.len);
}

static void on_answer(void *user, bool ok, Str result) {
    Fixture *f = user;
    f->answers++;
    f->answer_ok = ok;
    snprintf(f->answer, sizeof f->answer, "%.*s", STR_ARG(result));
}

static bool said(Fixture *f, const char *text) {
    return str_find((Str){(const char *)f->out.items, f->out.len}, str_from_cstr(text)) != STR_NPOS;
}

static char *in_dir(Fixture *f, const char *name) {
    return str_cstr(f->arena, str_fmt(f->arena, "%s/%s", f->dir, name));
}

// What the scripted gdb was told, one command a line.
static Str gdb_log(Fixture *f) {
    Str log = S("");
    os_read_file(f->arena, in_dir(f, "gdb.log"), &log);
    return log;
}

static bool told(Fixture *f, const char *command) {
    return str_find(gdb_log(f), str_from_cstr(command)) != STR_NPOS;
}

// A project folder: the program, its source, the chip's description, and how the scripted
// gdb is to behave.
static Fixture *setup(const char *mode) {
    Fixture *f = calloc(1, sizeof *f);
    f->arena = arena_new(0);
    snprintf(f->dir, sizeof f->dir, "/tmp/wye-gdb-XXXXXX");
    CHECK(test_temp_dir(f->dir) != NULL);
    // /tmp is a link on macOS, and gdb names files by where they really are.
    char real[1024];
    if (realpath(f->dir, real) && strlen(real) < sizeof f->dir)
        memcpy(f->dir, real, strlen(real) + 1);
    snprintf(f->source, sizeof f->source, "%s/prog.c", f->dir);
    CHECK(os_write_file(f->source, S("1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n")));
    CHECK(os_write_file(in_dir(f, "prog.elf"), S("\x7f"
                                                 "ELF")));
    CHECK(os_write_file(in_dir(f, "board.svd"), str_from_cstr(k_svd)));
    if (*mode) CHECK(os_write_file(in_dir(f, "gdb.mode"), str_from_cstr(mode)));
    f->s = dap_new((DapHost){.user = f, .output = on_output});
    return f;
}

// Starts the adapter with a configuration of the usual members, and `more` of them.
static void start(Fixture *f, const char *more) {
    char *argv[] = {WYE_GDB_BIN, NULL};
    Str args = str_fmt(f->arena,
                       "{\"gdb\":\"" WYE_FAKE_GDB "\",\"cwd\":\"%s\",\"program\":\"%s/prog.elf\""
                       "%s%s}",
                       f->dir, f->dir, *more ? "," : "", more);
    // What the adapter says of its own troubles is kept: see adapter_said.
    char *log = str_cstr(f->arena, str_fmt(f->arena, "%s/adapter.log", f->dir));
    DapLaunch launch = {.argv = argv, .log_path = log, .adapter = "gdb-mi", .arguments = args};
    CHECK(dap_start(f->s, &launch));
}

// Prints what the adapter wrote to its standard error, for a failure that has to be explained.
static void adapter_said(Fixture *f) {
    Str text;
    char *log = str_cstr(f->arena, str_fmt(f->arena, "%s/adapter.log", f->dir));
    if (os_read_file(f->arena, log, &text) && text.len)
        fprintf(stderr, "    the adapter said: %.*s\n", STR_ARG(text));
    else
        fprintf(stderr, "    the adapter said nothing\n");
}

static void teardown(Fixture *f) {
    dap_free(f->s);
    ArenaMark scratch = scratch_begin(NULL);
    char *argv[] = {"rm", "-rf", f->dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    scratch_end(scratch);
    array_free(&f->out);
    arena_free(f->arena);
    free(f);
}

#define WAIT_FOR(f, cond)                                                                          \
    do {                                                                                           \
        for (int i_ = 0; i_ < 15000 && !(cond); i_++) {                                            \
            dap_poll((f)->s);                                                                      \
            os_sleep_ms(1);                                                                        \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

static i64 var_named(DapSession *s, const char *name) {
    for (u32 i = 0; i < dap_var_count(s); i++)
        if (!strcmp(dap_var(s, i).name, name)) return i;
    return -1;
}

static const char *var_value(DapSession *s, const char *name) {
    i64 i = var_named(s, name);
    return i < 0 ? "(none)" : dap_var(s, (u32)i).value;
}

// Stopped at a row of the program's source, with the frame's variables shown.
static bool stopped_at(Fixture *f, u32 row) {
    DapSession *s = f->s;
    if (dap_state(s) != DAP_STOPPED || !dap_frame_count(s)) return false;
    DapFrame top = dap_frame(s, 0);
    return top.row == row && !strcmp(top.path, f->source) && var_named(s, "counter") >= 0;
}

static void open_var(Fixture *f, const char *name, const char *child) {
    i64 at = var_named(f->s, name);
    CHECK(at >= 0);
    if (at < 0) return;
    dap_var_toggle(f->s, (u32)at);
    WAIT_FOR(f, var_named(f->s, child) >= 0);
}

#define USUAL "\"target\":\"localhost:3333\""

TEST(gdb_adapter_writes_the_program_and_stops_at_a_breakpoint) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, f->source, 2));
    CHECK(dap_break_toggle(s, "/tmp/not-in-the-program.c", 4));
    start(f,
          USUAL ",\"load\":true,\"svd\":\"board.svd\",\"connectCommands\":[\"monitor reset halt\"],"
                "\"launchCommands\":[\"monitor reset init\"],"
                "\"initCommands\":[\"set remotetimeout 10\"]");
    WAIT_FOR(f, stopped_at(f, 2));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: breakpoint"));
    CHECK_EQ(dap_break_verified(s, f->source, 2), 1);
    CHECK_EQ(dap_break_verified(s, "/tmp/not-in-the-program.c", 4), 0);
    CHECK(said(f, "console:Loading section .text, 800 bytes\n"));
    CHECK(said(f, "console:Loading section .data, 200 bytes\n"));
    CHECK(said(f, "console:Wrote 1000 bytes to the target.\n"));
    CHECK(said(f, "stdout:target halted due to debug-request\n"));
    // In the order a probe needs: connected, halted, written, reset, and only then run.
    Str log = gdb_log(f);
    usize init = str_find(log, S("-interpreter-exec console \"set remotetimeout 10\""));
    usize connect = str_find(log, S("-target-select extended-remote localhost:3333"));
    usize halt = str_find(log, S("-interpreter-exec console \"monitor reset halt\""));
    usize load = str_find(log, S("-target-download"));
    usize reset = str_find(log, S("-interpreter-exec console \"monitor reset init\""));
    usize go = str_find(log, S("-exec-continue"));
    CHECK(init != STR_NPOS && init < connect && connect < halt && halt < load);
    CHECK(load < reset && reset < go && go != STR_NPOS);
    CHECK(told(f, str_cstr(f->arena,
                           str_fmt(f->arena, "-file-exec-and-symbols \"%s/prog.elf\"", f->dir))));
    CHECK(told(f, str_cstr(f->arena, str_fmt(f->arena, "-break-insert -f --source \"%s\" --line 3",
                                             f->source))));
    // The stack: the function, and below it an address gdb has no name for.
    CHECK_EQ(dap_frame_count(s), 2);
    CHECK_STR(str_from_cstr(dap_frame(s, 0).name), S("main"));
    CHECK_STR(str_from_cstr(dap_frame(s, 1).name), S("0x000001aa"));
    CHECK_STR(str_from_cstr(dap_frame(s, 1).path), S(""));
    CHECK_EQ(dap_thread_count(s), 1);
    CHECK_STR(str_from_cstr(dap_thread(s, 0).name), S("Remote target"));
    // The frame's variables are open; registers and peripherals wait to be asked for.
    CHECK_STR(str_from_cstr(var_value(s, "counter")), S("3"));
    CHECK_STR(str_from_cstr(var_value(s, "state")), S("{...}"));
    CHECK_STR(str_from_cstr(var_value(s, "name")), S("0x20000010 \"led\""));
    CHECK(var_named(s, "Registers") > var_named(s, "name"));
    CHECK(var_named(s, "Peripherals") > var_named(s, "Registers"));
    CHECK(!dap_var(s, (u32)var_named(s, "Peripherals")).expanded);
    CHECK(!told(f, "-data-read-memory-bytes"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_shows_structures_registers_and_peripherals) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, f->source, 2));
    start(f, USUAL ",\"svd\":\"board.svd\"");
    WAIT_FOR(f, stopped_at(f, 2));
    open_var(f, "state", "inner");
    CHECK_STR(str_from_cstr(var_value(s, "x")), S("30"));
    CHECK(told(f, "-var-create --thread 1 --frame 0 - * \"state\""));
    open_var(f, "inner", "deep");
    CHECK_STR(str_from_cstr(var_value(s, "deep")), S("7"));
    CHECK(told(f, "-var-list-children --all-values \"var1.inner\" 0 2000"));

    open_var(f, "Registers", "pc");
    CHECK_STR(str_from_cstr(var_value(s, "r0")), S("0x3"));
    CHECK_STR(str_from_cstr(var_value(s, "sp")), S("0x20001000"));
    CHECK_STR(str_from_cstr(var_value(s, "pc")), S("0x1000000c"));
    CHECK_EQ(var_named(s, ""), -1); // a hole in the numbering is not a register

    open_var(f, "Peripherals", "TIMER");
    CHECK_STR(str_from_cstr(var_value(s, "TIMER")), S("0x40000000"));
    CHECK(var_named(s, "EDGE") < var_named(s, "TIMER") && var_named(s, "VOID") > 0);
    CHECK(!told(f, "-data-read-memory-bytes"));
    open_var(f, "TIMER", "STATUS");
    CHECK_STR(str_from_cstr(var_value(s, "CTRL")), S("0x03020100"));
    CHECK_STR(str_from_cstr(var_value(s, "COUNT")), S("0x07060504"));
    CHECK_STR(str_from_cstr(var_value(s, "CLEAR")), S("<write-only>"));
    CHECK_STR(str_from_cstr(var_value(s, "FIFO")), S("<not read: reading changes it>"));
    CHECK_STR(str_from_cstr(var_value(s, "STATUS")), S("0x10"));
    // Two registers side by side are one read; nothing reads the two that must not be.
    CHECK(told(f, "-data-read-memory-bytes 0x40000000 8\n"));
    CHECK(told(f, "-data-read-memory-bytes 0x40000010 1\n"));
    CHECK(!told(f, "-data-read-memory-bytes 0x40000008"));
    CHECK(!told(f, "-data-read-memory-bytes 0x4000000c"));
    open_var(f, "CTRL", "DIV [15:8]");
    CHECK_STR(str_from_cstr(var_value(s, "DIV [15:8]")), S("0x1"));
    CHECK_STR(str_from_cstr(var_value(s, "ENABLE [0]")), S("0"));
    CHECK(!dap_var(s, (u32)var_named(s, "COUNT")).parent);
    // A run with a hole in it is read again, register by register.
    open_var(f, "EDGE", "C");
    CHECK_STR(str_from_cstr(var_value(s, "A")), S("0x03020100"));
    CHECK_STR(str_from_cstr(var_value(s, "B")), S("0x07060504"));
    CHECK_STR(str_from_cstr(var_value(s, "C")), S("<cannot be read>"));
    CHECK(told(f, "-data-read-memory-bytes 0x40001000 12\n"));
    CHECK(told(f, "-data-read-memory-bytes 0x40001008 4\n"));
    open_var(f, "VOID", "X");
    CHECK_STR(str_from_cstr(var_value(s, "X")), S("<cannot be read>"));

    // At the next stop the variable objects of this one are given back to gdb.
    dap_step_over(s);
    WAIT_FOR(f, stopped_at(f, 3));
    WAIT_FOR(f, told(f, "-var-delete \"var1\""));
    CHECK(said(f, "stdout:hello from the board\n") == false); // a step prints nothing
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_steps_pauses_and_goes_on) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    start(f, USUAL ",\"stopOnEntry\":true");
    WAIT_FOR(f, stopped_at(f, 0));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: entry"));
    CHECK(!told(f, "-exec-continue"));
    dap_step_over(s);
    WAIT_FOR(f, stopped_at(f, 1));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: step"));
    dap_step_in(s);
    WAIT_FOR(f, stopped_at(f, 2));
    CHECK(told(f, "-exec-next --thread 1\n") && told(f, "-exec-step --thread 1\n"));
    // Out of the outermost function there is nowhere to go: it stays, and says why.
    dap_step_out(s);
    WAIT_FOR(f, said(f, "\"finish\" not meaningful in the outermost frame."));
    WAIT_FOR(f, stopped_at(f, 2));
    // Nothing ahead to stop at: it runs until it is paused.
    dap_continue(s);
    WAIT_FOR(f, said(f, "stdout:hello from the board\n"));
    CHECK_EQ(dap_state(s), DAP_RUNNING);
    for (int i = 0; i < 50; i++) dap_poll(s), os_sleep_ms(1);
    CHECK_EQ(dap_state(s), DAP_RUNNING);
    dap_pause(s);
    WAIT_FOR(f, stopped_at(f, 9));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: pause"));
    CHECK_EQ(dap_frame_count(s), 3);
    CHECK_STR(str_from_cstr(dap_frame(s, 0).name), S("loop"));
    CHECK_STR(str_from_cstr(dap_frame(s, 1).name), S("main"));
    CHECK_EQ(dap_frame(s, 1).row, 4);
    // The caller's own variables.
    dap_select_frame(s, 1);
    WAIT_FOR(f, var_named(s, "argc") >= 0);
    CHECK(told(f, "-stack-list-variables --thread 1 --frame 1 --simple-values"));
    dap_step_out(s);
    WAIT_FOR(f, stopped_at(f, 4));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: step"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    // Let go of, the board runs on: gdb detached before it was told to leave.
    Str log = gdb_log(f);
    usize detach = str_find(log, S("-target-detach")), leave = str_find(log, S("-gdb-exit"));
    CHECK(detach != STR_NPOS && leave != STR_NPOS && detach < leave);
    teardown(f);
}

// A breakpoint set while the program runs: it is stopped for that, unseen, and set going
// again; with a gdb that cannot listen while the program runs, by Ctrl-C.
static void breakpoint_while_running(const char *mode) {
    Fixture *f = setup(mode);
    DapSession *s = f->s;
    start(f, USUAL);
    WAIT_FOR(f, dap_state(s) == DAP_RUNNING && told(f, "-exec-continue"));
    u64 place = dap_place_serial(s);
    CHECK(dap_break_toggle(s, f->source, 7));
    WAIT_FOR(f, stopped_at(f, 7));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: breakpoint"));
    CHECK_EQ(dap_break_verified(s, f->source, 7), 1);
    // The stop that made room for it was never shown.
    CHECK(!said(f, "SIGINT"));
    CHECK(dap_place_serial(s) != place);
    Str log = gdb_log(f);
    usize interrupt = str_find(log, S("-exec-interrupt"));
    usize insert = str_find(log, S("-break-insert"));
    CHECK(interrupt != STR_NPOS && insert != STR_NPOS && interrupt < insert);
    // Removed while it stands still: nothing is interrupted for that.
    CHECK(!dap_break_toggle(s, f->source, 7));
    WAIT_FOR(f, told(f, "-break-delete 1"));
    dap_continue(s);
    WAIT_FOR(f, dap_state(s) == DAP_RUNNING);
    dap_pause(s);
    WAIT_FOR(f, stopped_at(f, 9));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: pause"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK(told(f, "-target-detach"));
    teardown(f);
}

TEST(gdb_adapter_sets_a_breakpoint_while_the_program_runs) {
    breakpoint_while_running("");
}

// gdb answers a continue before it reports the program as running: a pause asked in between
// is not lost.
TEST(gdb_adapter_pauses_a_program_it_has_just_set_going) {
    Fixture *f = setup("late");
    DapSession *s = f->s;
    start(f, USUAL);
    WAIT_FOR(f, dap_state(s) == DAP_RUNNING && told(f, "-exec-continue"));
    dap_pause(s);
    WAIT_FOR(f, dap_state(s) == DAP_STOPPED);
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: pause"));
    CHECK(told(f, "-exec-interrupt"));
    // And once more, from a stop.
    dap_continue(s);
    WAIT_FOR(f, dap_state(s) == DAP_RUNNING);
    dap_pause(s);
    WAIT_FOR(f, dap_state(s) == DAP_STOPPED);
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: pause"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_interrupts_a_gdb_that_cannot_listen) {
    breakpoint_while_running("sync");
}

TEST(gdb_adapter_console_takes_expressions_and_commands) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, f->source, 2));
    CHECK(dap_watch_add(s, S("counter * 2")));
    CHECK(dap_watch_add(s, S("info line")));
    start(f, USUAL);
    WAIT_FOR(f, stopped_at(f, 2) && dap_watch(s, 0).value[0] && dap_watch(s, 1).value[0]);
    CHECK_STR(str_from_cstr(dap_watch(s, 0).value), S("6"));
    // A watch is an expression and nothing else: what is not one is never run as a command.
    CHECK(dap_watch(s, 1).failed);
    CHECK_STR(str_from_cstr(dap_watch(s, 1).value),
              S("No symbol \"info line\" in current context."));
    CHECK(!told(f, "-interpreter-exec console \"info line\""));

    dap_evaluate(s, S("counter"), on_answer, f);
    WAIT_FOR(f, f->answers == 1);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("3"));
    // Not an expression: a command, and what it prints is the answer.
    dap_evaluate(s, S("info line"), on_answer, f);
    WAIT_FOR(f, f->answers == 2);
    CHECK(f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("Line 3 of \"prog.c\"."));
    CHECK(!said(f, "console:Line 3")); // once, not twice
    // Neither: what was wrong with it as an expression.
    dap_evaluate(s, S("nonsense"), on_answer, f);
    WAIT_FOR(f, f->answers == 3);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("No symbol \"nonsense\" in current context."));
    // A backtick says it is a command, whatever it looks like.
    dap_evaluate(s, S("`counter"), on_answer, f);
    WAIT_FOR(f, f->answers == 4);
    CHECK(!f->answer_ok);
    CHECK_STR(str_from_cstr(f->answer), S("Undefined command: \"counter\".  Try \"help\"."));
    CHECK(!said(f, "console:Undefined command")); // the answer says it already
    // A command that sets the program going: the editor follows.
    dap_evaluate(s, S("monitor reset halt"), on_answer, f);
    WAIT_FOR(f, f->answers == 5);
    CHECK_STR(str_from_cstr(f->answer), S("target halted due to debug-request"));
    dap_evaluate(s, S("-exec continue"), on_answer, f);
    WAIT_FOR(f, f->answers == 6);
    WAIT_FOR(f, stopped_at(f, 2));
    CHECK_STR(str_from_cstr(dap_watch(s, 0).value), S("6"));
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_runs_to_the_entry_point) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    start(f, USUAL ",\"runToEntryPoint\":\"main\",\"hardwareBreakpoints\":true");
    WAIT_FOR(f, stopped_at(f, 1));
    CHECK_STR(str_from_cstr(dap_status(s)), S("stopped: breakpoint"));
    CHECK(told(f, "-break-insert -t -h \"main\"\n"));
    // The stack is asked of the thread that stopped, from its innermost frame.
    WAIT_FOR(f, told(f, "-stack-list-frames --thread 1 0 "));
    CHECK(dap_break_toggle(s, f->source, 5));
    WAIT_FOR(f, dap_break_verified(s, f->source, 5) == 1);
    CHECK(
        told(f, str_cstr(f->arena, str_fmt(f->arena, "-break-insert -f -h --source \"%s\" --line 6",
                                           f->source))));
    // A line the program does not have: gdb says no, and the breakpoint is not placed.
    CHECK(dap_break_toggle(s, f->source, 40));
    WAIT_FOR(f, told(f, "--line 41"));
    WAIT_FOR(f, dap_break_verified(s, f->source, 40) == 0);
    CHECK_EQ(dap_break_verified(s, f->source, 5), 1);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_reports_the_end_of_the_program) {
    Fixture *f = setup("exits");
    DapSession *s = f->s;
    start(f, USUAL);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(s)), S("exited with code 3"));
    CHECK(said(f, "stdout:hello from the board\n"));
    teardown(f);
}

static bool process_alive(Fixture *f, const char *pid_file) {
    Str text = S("");
    if (!os_read_file(f->arena, in_dir(f, pid_file), &text)) return false;
    int pid = atoi(str_cstr(f->arena, str_trim(text)));
    return pid > 1 && kill(pid, 0) == 0;
}

TEST(gdb_adapter_starts_the_gdb_server_and_waits_for_it) {
    // The first attempts to connect find nobody listening, as with a server still starting.
    Fixture *f = setup("refuse=2");
    DapSession *s = f->s;
    CHECK(dap_break_toggle(s, f->source, 2));
    start(f, USUAL ",\"server\":\"echo $$ > server.pid; echo listening on 3333 >&2; "
                   "exec sleep 600\"");
    WAIT_FOR(f, stopped_at(f, 2));
    CHECK(said(f, "console:listening on 3333\n"));
    CHECK(!said(f, "Connection refused")); // expected, and not shown
    CHECK(process_alive(f, "server.pid"));
    Str log = gdb_log(f);
    usize first = str_find(log, S("-target-select"));
    CHECK(first != STR_NPOS &&
          str_find(str_sub(log, first + 1, log.len), S("-target-select")) != STR_NPOS);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    // The server was started for this session and ends with it.
    WAIT_FOR(f, !process_alive(f, "server.pid"));
    teardown(f);
}

TEST(gdb_adapter_takes_the_server_as_a_list_of_words) {
    Fixture *f = setup("");
    start(f, USUAL ",\"stopOnEntry\":true,\"server\":[\"/bin/sh\",\"-c\","
                   "\"echo $$ > server.pid; echo two  words; exec sleep 600\"]");
    WAIT_FOR(f, stopped_at(f, 0));
    WAIT_FOR(f, said(f, "console:two words\n"));
    CHECK(process_alive(f, "server.pid"));
    Str text = S("");
    CHECK(os_read_file(f->arena, in_dir(f, "server.pid"), &text));
    int pid = atoi(str_cstr(f->arena, str_trim(text)));
    // The editor goes away without a word: the adapter still ends what it started.
    teardown(f);
    bool gone = false;
    for (int i = 0; i < 5000 && !gone; i++) {
        gone = pid > 1 && kill(pid, 0) != 0;
        if (!gone) os_sleep_ms(1);
    }
    CHECK(gone);
}

static void fails_to_launch(const char *mode, const char *more, const char *why) {
    Fixture *f = setup(mode);
    DapSession *s = f->s;
    start(f, more);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(s)), str_from_cstr(why));
    if (!str_eq(str_from_cstr(dap_status(s)), str_from_cstr(why))) adapter_said(f);
    teardown(f);
}

TEST(gdb_adapter_says_why_it_cannot_launch) {
    fails_to_launch("", "\"load\":true",
                    "cannot launch: the configuration names no \"target\": where gdb connects, "
                    "such as \"localhost:3333\"");
    fails_to_launch("refuse=1", USUAL,
                    "cannot launch: cannot connect to localhost:3333: localhost:3333: Connection "
                    "refused.");
    fails_to_launch("refuse=99", USUAL ",\"server\":\"echo no probe found; exit 1\"",
                    "cannot launch: the gdb server ended before gdb could connect to "
                    "localhost:3333");
    fails_to_launch("", USUAL ",\"initCommands\":[\"frobnicate now\"]",
                    "cannot launch: initCommands: \"frobnicate now\" failed: Undefined command: "
                    "\"frobnicate\".  Try \"help\".");
    fails_to_launch("", USUAL ",\"server\":7",
                    "cannot launch: \"server\" is a command line, or a list of its words");
    fails_to_launch("", "\"target\":\"a\\nb\"", "cannot launch: \"target\" is one line");
    fails_to_launch("dies", USUAL ",\"load\":true",
                    "cannot launch: cannot write the program to the target: gdb has ended");
}

TEST(gdb_adapter_says_which_gdb_or_program_is_missing) {
    Fixture *f = setup("");
    DapSession *s = f->s;
    char *argv[] = {WYE_GDB_BIN, NULL};
    Str args =
        str_fmt(f->arena, "{\"gdb\":\"no-such-gdb-anywhere\",\"cwd\":\"%s\"," USUAL "}", f->dir);
    DapLaunch launch = {.argv = argv, .adapter = "gdb-mi", .arguments = args};
    CHECK(dap_start(s, &launch));
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_STR(str_from_cstr(dap_status(s)),
              S("cannot launch: no-such-gdb-anywhere is not installed"));
    args = str_fmt(f->arena,
                   "{\"gdb\":\"" WYE_FAKE_GDB
                   "\",\"cwd\":\"%s\",\"program\":\"%s/missing.elf\"," USUAL "}",
                   f->dir, f->dir);
    launch.arguments = args;
    CHECK(dap_start(s, &launch));
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    CHECK_STR(
        str_from_cstr(dap_status(s)),
        str_fmt(f->arena, "cannot launch: %s/missing.elf: No such file or directory.", f->dir));
    // A target written as gdb's own words is passed as it is.
    args = str_fmt(f->arena,
                   "{\"gdb\":\"" WYE_FAKE_GDB "\",\"cwd\":\"%s\",\"stopOnEntry\":true,"
                   "\"svd\":\"missing.svd\",\"target\":\"remote /dev/cu.probe\"}",
                   f->dir);
    launch.arguments = args;
    CHECK(dap_start(s, &launch));
    WAIT_FOR(f, dap_state(s) == DAP_STOPPED);
    CHECK(told(f, "-target-select remote /dev/cu.probe\n"));
    CHECK(said(f, "console:Peripherals are not shown: "));
    WAIT_FOR(f, var_named(s, "Registers") >= 0);
    CHECK_EQ(var_named(s, "Peripherals"), -1);
    dap_stop(s);
    WAIT_FOR(f, dap_state(s) == DAP_OFF);
    teardown(f);
}

TEST(gdb_adapter_is_found_beside_the_program) {
    Arena *a = arena_new(0);
    DapConfigs configs = {0};
    Str error = S("");
    CHECK(
        dap_configs_load(&configs,
                         S("[{\"label\":\"board\",\"adapter\":\"gdb-mi\",\"program\":\"a.elf\","
                           "\"target\":\"localhost:3333\",\"svd\":\"${workspaceFolder}/c.svd\"}]"),
                         true, a, &error));
    CHECK_EQ(configs.len, 1);
    char **argv = dap_adapter_command(&configs.items[0], a, &error);
    CHECK(argv != NULL);
    if (argv) {
        CHECK(str_ends_with(str_from_cstr(argv[0]), S("/wye-gdb")));
        CHECK(argv[1] == NULL);
        CHECK(os_file_info(argv[0]).exists);
    }
    Str args = dap_launch_arguments(&configs.items[0], "/proj", a);
    CHECK(str_find(args, S("\"program\":\"/proj/a.elf\"")) != STR_NPOS);
    CHECK(str_find(args, S("\"svd\":\"/proj/c.svd\"")) != STR_NPOS);
    CHECK(str_find(args, S("\"cwd\":\"/proj\"")) != STR_NPOS);
    dap_configs_free(&configs);
    arena_free(a);
}
