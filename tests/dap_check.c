// `make dap`, the debugger as far as a machine can take it: the debug
// adapter client against a real lldb-dap.
//
//   1. tests/dap_crash.c, built for the purpose: a breakpoint, the stack,
//      variables, a step, an expression, and then the crash (a write through
//      NULL) with the stack that led to it.
//   2. The same program again: a breakpoint with a condition, a logpoint, a
//      breakpoint on data and one on a function, a variable changed, a value
//      under the pointer, the disassembly and a step by instruction.
//   3. One of Wye's own binaries, the unit tests: a breakpoint in
//      src/text/rope.c, reached from a test.
//
//   dap_check PROJECT_ROOT CRASH_PROGRAM
#include "debug/dap.h"
#include "platform/os.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

static DapSession *g_s;
static Arena *g_arena;
static u32 g_failures;
static u64 g_sent;
static ByteBuf g_out;
static bool g_answered, g_answer_ok;
static char g_answer[256];

static void on_output(void *user, const char *category, Str text) {
    UNUSED(user);
    UNUSED(category);
    array_append(&g_out, (const u8 *)text.ptr, text.len);
}

static void on_answer(void *user, bool ok, Str result) {
    UNUSED(user);
    g_answered = true;
    g_answer_ok = ok;
    snprintf(g_answer, sizeof g_answer, "%.*s", STR_ARG(result));
}

static bool wait_for(u32 seconds, bool (*done)(void)) {
    for (u64 end = os_now_ns() + seconds * 1000000000ull; os_now_ns() < end;) {
        dap_poll(g_s);
        if (done()) return true;
        os_sleep_ms(1);
    }
    return false;
}

// Stopped, with the stack and the variables of the frame.
static bool settled(void) {
    if (dap_state(g_s) != DAP_STOPPED || !dap_frame_count(g_s)) return false;
    bool members = false;
    for (u32 i = 0; i < dap_var_count(g_s); i++) members |= dap_var(g_s, i).depth > 0;
    if (!members) return false;
    for (u32 i = 0; i < dap_watch_count(g_s); i++)
        if (!dap_watch(g_s, i).value[0]) return false;
    return true;
}
static bool off(void) {
    return dap_state(g_s) == DAP_OFF;
}
static bool answered(void) {
    return g_answered;
}

static void check(bool ok, const char *what, const char *detail) {
    printf("%s  %-40s %-34.34s %5.0f ms\n", ok ? "ok  " : "FAIL", what, detail,
           (f64)(os_now_ns() - g_sent) / 1e6);
    g_failures += !ok;
    g_sent = os_now_ns();
}

// The row of the first line that contains `needle`.
static u32 row_of(const char *path, const char *needle) {
    Str text;
    if (!os_read_file(g_arena, path, &text)) {
        printf("cannot read %s\n", path);
        exit(1);
    }
    usize at = str_find(text, str_from_cstr(needle));
    if (at == STR_NPOS) {
        printf("cannot find \"%s\" in %s\n", needle, path);
        exit(1);
    }
    u32 row = 0;
    for (usize i = 0; i < at; i++) row += text.ptr[i] == '\n';
    return row;
}

static const char *var_value(const char *name) {
    for (u32 i = 0; i < dap_var_count(g_s); i++)
        if (!strcmp(dap_var(g_s, i).name, name)) return dap_var(g_s, i).value;
    return NULL;
}

static u32 var_index(const char *name) {
    for (u32 i = 0; i < dap_var_count(g_s); i++)
        if (!strcmp(dap_var(g_s, i).name, name) && !dap_var(g_s, i).scope) return i;
    return UINT32_MAX;
}

static bool ends_with(const char *s, const char *tail) {
    return str_ends_with(str_from_cstr(s), str_from_cstr(tail));
}

static bool start(const char *root, const char *program, const char *args) {
    Str json = str_fmt(g_arena,
                       "[{\"label\":\"check\",\"adapter\":\"lldb-dap\",\"program\":\"%s\","
                       "\"args\":[%s]}]",
                       program, args);
    DapConfigs configs = {0};
    Str error = {0};
    if (!dap_configs_load(&configs, json, false, g_arena, &error)) return false;
    char **argv = dap_adapter_command(&configs.items[0], g_arena, &error);
    if (!argv) {
        printf("%.*s\n", STR_ARG(error));
        exit(1);
    }
    printf("adapter: %s %s\n", argv[0], argv[1] ? argv[1] : "");
    DapLaunch launch = {.argv = argv,
                        .cwd = root,
                        .log_path =
                            str_cstr(g_arena, str_fmt(g_arena, "%s/build/dap/adapter.log", root)),
                        .adapter = "lldb-dap",
                        .arguments = dap_launch_arguments(&configs.items[0], root, g_arena)};
    bool ok = dap_start(g_s, &launch);
    dap_configs_free(&configs);
    g_sent = os_now_ns();
    return ok;
}

static void print_stack(void) {
    for (u32 i = 0; i < dap_frame_count(g_s) && i < 8; i++) {
        DapFrame f = dap_frame(g_s, i);
        const char *name = strrchr(f.path, '/');
        printf("      %s #%u %s  %s:%u\n", i == dap_current_frame(g_s) ? ">" : " ", i, f.name,
               name ? name + 1 : "(no source)", f.row + 1);
    }
}

static int check_programs(const char *root, const char *crash) {
    char detail[256];

    // --- 1. the program that crashes ---
    printf("== %s\n", crash);
    char *source = str_cstr(g_arena, str_fmt(g_arena, "%s/tests/dap_crash.c", root));
    u32 at = row_of(source, "// break here"), bad = row_of(source, "// the crash");
    dap_break_toggle(g_s, source, at);
    dap_watch_add(g_s, S("count * 2"));
    check(start(root, crash, ""), "the adapter starts", "");
    if (!wait_for(60, settled)) {
        // Often macOS refusing to let a debugger attach: say what is known.
        printf("FAIL  the program never stopped. State: %s\n%.*s\n", dap_status(g_s),
               (int)MIN(g_out.len, 2000), (const char *)g_out.items);
        return 1;
    }
    DapFrame top = dap_frame(g_s, 0);
    snprintf(detail, sizeof detail, "%s", dap_status(g_s));
    check(!strcmp(dap_stop_reason(g_s), "breakpoint"), "stops at the breakpoint", detail);
    snprintf(detail, sizeof detail, "%s dap_crash.c:%u", top.name, top.row + 1);
    check(strstr(top.name, "fill") && ends_with(top.path, "/tests/dap_crash.c") && top.row == at,
          "top frame with its source line", detail);
    snprintf(detail, sizeof detail, "%u frames", dap_frame_count(g_s));
    check(dap_frame_count(g_s) >= 2 && strstr(dap_frame(g_s, 1).name, "main"), "the stack", detail);
    check(dap_break_verified(g_s, source, at) == 1, "the breakpoint is placed", "");
    const char *count = var_value("count");
    snprintf(detail, sizeof detail, "count = %s", count ? count : "?");
    check(count && !strcmp(count, "3"), "variables of the frame", detail);
    // pt is a pointer to a struct: its members come when the row is opened.
    for (u32 i = 0; i < dap_var_count(g_s); i++)
        if (!strcmp(dap_var(g_s, i).name, "pt")) dap_var_toggle(g_s, i);
    for (int i = 0; i < 3000 && !var_value("x"); i++) {
        dap_poll(g_s);
        os_sleep_ms(1);
    }
    snprintf(detail, sizeof detail, "pt->x = %s", var_value("x") ? var_value("x") : "?");
    check(var_value("x") && !strcmp(var_value("x"), "1"), "members of a variable", detail);
    snprintf(detail, sizeof detail, "count * 2 = %s", dap_watch(g_s, 0).value);
    check(!strcmp(dap_watch(g_s, 0).value, "6"), "a watch", detail);
    dap_evaluate(g_s, S("count + 40"), on_answer, NULL);
    wait_for(20, answered);
    snprintf(detail, sizeof detail, "count + 40 = %s", g_answer);
    check(g_answer_ok && strstr(g_answer, "43"), "an expression in the console", detail);

    dap_step_over(g_s);
    wait_for(30, settled);
    snprintf(detail, sizeof detail, "line %u", dap_frame(g_s, 0).row + 1);
    check(!strcmp(dap_stop_reason(g_s), "step") && dap_frame(g_s, 0).row == at + 1, "step over",
          detail);

    dap_continue(g_s);
    wait_for(30, settled);
    snprintf(detail, sizeof detail, "%s", dap_status(g_s));
    check(!strcmp(dap_stop_reason(g_s), "exception"), "the crash stops the program", detail);
    top = dap_frame(g_s, dap_current_frame(g_s));
    snprintf(detail, sizeof detail, "%s dap_crash.c:%u", top.name, top.row + 1);
    check(strstr(top.name, "poke") && top.row == bad, "at the line that crashed", detail);
    print_stack();
    bool chain = dap_frame_count(g_s) >= 3 && strstr(dap_frame(g_s, 1).name, "fill") &&
                 strstr(dap_frame(g_s, 2).name, "main");
    check(chain, "the stack that led to it", "poke < fill < main");
    const char *p = var_value("p");
    snprintf(detail, sizeof detail, "p = %s", p ? p : "?");
    check(p && (strstr(p, "0x0000000000000000") || !strcmp(p, "NULL")), "the pointer it wrote to",
          detail);
    dap_select_frame(g_s, 1);
    wait_for(20, settled);
    const char *total = var_value("total");
    snprintf(detail, sizeof detail, "total = %s", total ? total : "?");
    check(total && !strcmp(total, "3"), "variables of the caller", detail);
    dap_stop(g_s);
    check(wait_for(20, off), "the run ends when told", dap_status(g_s));

    // --- 2. the same program, with what a breakpoint does besides stopping ---
    printf("== %s, again\n", crash);
    dap_breaks_clear(g_s);
    dap_watch_remove(g_s, 0);
    u32 loop = row_of(source, "// the loop"), fill_x = row_of(source, "pt->x = total;");
    DapBreakSettings when = {S("i == 2"), S(""), S("")};
    DapBreakSettings logs = {S(""), S(""), S("total is {total}")};
    dap_break_set(g_s, source, loop, &when);
    dap_break_set(g_s, source, fill_x, &logs);
    dap_func_break_add(g_s, S("poke"), NULL);
    array_clear(&g_out);
    check(start(root, crash, ""), "the adapter starts", "");
    wait_for(60, settled);
    const char *i_value = var_value("i");
    snprintf(detail, sizeof detail, "line %u, i = %s", dap_frame(g_s, 0).row + 1,
             i_value ? i_value : "?");
    check(dap_frame(g_s, 0).row == loop && i_value && !strcmp(i_value, "2"),
          "a condition chooses the stop", detail);

    g_answered = false;
    dap_data_break_add(g_s, var_index("total"), on_answer, NULL);
    wait_for(20, answered);
    snprintf(detail, sizeof detail, "%s", g_answer);
    check(g_answer_ok && dap_can_data_break(g_s), "a breakpoint on data is taken", detail);
    dap_break_toggle(g_s, source, loop);
    dap_continue(g_s);
    wait_for(30, settled);
    snprintf(detail, sizeof detail, "%s", dap_status(g_s));
    // Some lldb-dap versions report both kinds of stop as just "breakpoint".
    const char *written = var_value("total");
    check(dap_data_break(g_s, 0).verified == 1 && written && !strcmp(written, "3") &&
              (strstr(dap_stop_reason(g_s), "data") || strstr(dap_stop_text(g_s), "watchpoint")),
          "it stops when the data is written", detail);
    dap_data_break_remove(g_s, 0);

    dap_continue(g_s);
    wait_for(30, settled);
    top = dap_frame(g_s, 0);
    snprintf(detail, sizeof detail, "%s, %s", top.name, dap_status(g_s));
    check(dap_func_break(g_s, 0).verified == 1 && strstr(top.name, "poke") &&
              strstr(dap_stop_reason(g_s), "breakpoint"),
          "a breakpoint on a function", detail);
    check(str_find((Str){(const char *)g_out.items, g_out.len}, S("total is 3")) != STR_NPOS,
          "a logpoint logs instead of stopping", "total is 3");

    g_answered = false;
    dap_var_set(g_s, var_index("value"), S("7"), on_answer, NULL);
    wait_for(20, answered);
    snprintf(detail, sizeof detail, "value = %s", g_answer);
    check(g_answer_ok && !strcmp(g_answer, "7") && dap_can_set_variable(g_s), "a variable changed",
          detail);
    g_answered = false;
    dap_evaluate_hover(g_s, S("value"), on_answer, NULL);
    wait_for(20, answered);
    snprintf(detail, sizeof detail, "value = %s", g_answer);
    check(g_answer_ok && !strcmp(g_answer, "7"), "a value under the pointer", detail);

    u64 serial = dap_disassembly_serial(g_s);
    bool asked = dap_disassemble(g_s);
    for (int i = 0; i < 20000 && asked && dap_disassembly_serial(g_s) == serial; i++) {
        dap_poll(g_s);
        os_sleep_ms(1);
    }
    u32 current = UINT32_MAX;
    for (u32 i = 0; i < dap_instruction_count(g_s); i++)
        if (dap_instruction(g_s, i).current) current = i;
    snprintf(detail, sizeof detail, "%u instructions, %s", dap_instruction_count(g_s),
             current < UINT32_MAX ? dap_instruction(g_s, current).text : "none current");
    check(asked && current < UINT32_MAX, "the disassembly", detail);
    char before[64];
    snprintf(before, sizeof before, "%s",
             current < UINT32_MAX ? dap_instruction(g_s, current).address : "");
    dap_step_by_instruction(g_s, true);
    dap_step_over(g_s);
    wait_for(30, settled);
    serial = dap_disassembly_serial(g_s);
    asked = dap_disassemble(g_s);
    for (int i = 0; i < 20000 && asked && dap_disassembly_serial(g_s) == serial; i++) {
        dap_poll(g_s);
        os_sleep_ms(1);
    }
    current = UINT32_MAX;
    for (u32 i = 0; i < dap_instruction_count(g_s); i++)
        if (dap_instruction(g_s, i).current) current = i;
    const char *after = current < UINT32_MAX ? dap_instruction(g_s, current).address : "";
    snprintf(detail, sizeof detail, "%s -> %s", before, after);
    check(strstr(dap_frame(g_s, 0).name, "poke") && *after && strcmp(before, after) != 0,
          "a step by instruction", detail);
    dap_step_by_instruction(g_s, false);
    dap_func_break_remove(g_s, 0);
    dap_stop(g_s);
    check(wait_for(20, off), "the run ends when told", dap_status(g_s));

    // --- 3. Wye's own tests, stopped inside the rope ---
    char *tests = str_cstr(g_arena, str_fmt(g_arena, "%s/build/debug/wye_tests", root));
    char *rope = str_cstr(g_arena, str_fmt(g_arena, "%s/src/text/rope.c", root));
    printf("== %s rope\n", tests);
    dap_breaks_clear(g_s);
    dap_watch_remove(g_s, 0);
    u32 in_rope = row_of(rope, "\nRope rope_from_str(Str s) {") + 2;
    dap_break_toggle(g_s, rope, in_rope);
    check(start(root, tests, "\"rope\""), "the adapter starts", "");
    if (!wait_for(120, settled)) {
        printf("FAIL  the tests never stopped. State: %s\n", dap_status(g_s));
        return 1;
    }
    top = dap_frame(g_s, 0);
    snprintf(detail, sizeof detail, "%s rope.c:%u", top.name, top.row + 1);
    check(strstr(top.name, "rope_from_str") && ends_with(top.path, "/src/text/rope.c") &&
              top.row == in_rope,
          "breakpoint in src/text/rope.c", detail);
    print_stack();
    bool from_test = false;
    for (u32 i = 1; i < dap_frame_count(g_s); i++)
        from_test |= strstr(dap_frame(g_s, i).path, "/tests/") != NULL;
    snprintf(detail, sizeof detail, "%u frames", dap_frame_count(g_s));
    check(from_test, "called from a test", detail);
    const char *text = var_value("s");
    snprintf(detail, sizeof detail, "s = %.40s", text ? text : "?");
    check(text != NULL, "the argument of the function", detail);
    g_answered = false;
    dap_evaluate(g_s, S("s.len"), on_answer, NULL);
    wait_for(20, answered);
    snprintf(detail, sizeof detail, "s.len = %s", g_answer);
    check(g_answer_ok, "an expression", detail);
    dap_step_out(g_s);
    wait_for(60, settled);
    top = dap_frame(g_s, 0);
    snprintf(detail, sizeof detail, "%s", top.name);
    check(!strstr(top.name, "rope_from_str"), "step out, to the caller", detail);
    dap_stop(g_s);
    check(wait_for(20, off), "the run ends when told", dap_status(g_s));

    printf(g_failures ? "%u checks failed\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        printf("usage: dap_check PROJECT_ROOT CRASH_PROGRAM\n");
        return 2;
    }
    char root[PATH_MAX], crash[PATH_MAX];
    if (!realpath(argv[1], root) || !realpath(argv[2], crash)) {
        printf("cannot find %s or %s\n", argv[1], argv[2]);
        return 1;
    }
    g_arena = arena_new(0);
    g_s = dap_new((DapHost){.output = on_output});
    int result = check_programs(root, crash);
    dap_free(g_s);
    array_free(&g_out);
    arena_free(g_arena);
    return result;
}
