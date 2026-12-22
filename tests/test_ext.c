// Tests of the WebAssembly interpreter and the extension loader.
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "ext/extension.h"
#include "ext/registry.h"
#include "ext/run.h"
#include "ext/tool.h"
#include "ext/wasm.h"
#include "platform/os.h"
#include "wasm_build.h"

#include <dirent.h>
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// --- the interpreter ----------------------------------------------------------

static u64 F32(f32 f) {
    u32 bits;
    memcpy(&bits, &f, 4);
    return bits;
}
static u64 F64(f64 f) {
    u64 bits;
    memcpy(&bits, &f, 8);
    return bits;
}
static f32 to_f32(u64 slot) {
    u32 bits = (u32)slot;
    f32 f;
    memcpy(&f, &bits, 4);
    return f;
}
static f64 to_f64(u64 slot) {
    f64 f;
    memcpy(&f, &slot, 8);
    return f;
}

#define CODE(...) (const u8[]){__VA_ARGS__}, sizeof((const u8[]){__VA_ARGS__})

// A module with one exported function "f" and one page of memory that may
// grow to two.
static ByteBuf one_function(const char *params, const char *results, const char *locals,
                            const u8 *code, usize len) {
    WasmBuild b = {0};
    u32 f = wb_func(&b, wb_type(&b, params, results), locals, code, len);
    wb_memory(&b, 1, 2);
    wb_export(&b, "f", 0, f);
    wb_export(&b, "memory", 2, 0);
    return wb_finish(&b);
}

static WasmTrap run_bytes(ByteBuf bytes, const u64 *args, u32 nargs, u64 *result, u32 nresults,
                          const WasmLimits *limits) {
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    if (!m) test_fail(__FILE__, __LINE__, "module rejected: %s", error);
    array_free(&bytes);
    if (!m) return WASM_TRAP_CALL;
    WasmInstance *in = wasm_instantiate(m, NULL, 0, NULL, limits, error, sizeof error);
    if (!in) test_fail(__FILE__, __LINE__, "not instantiated: %s", error);
    WasmTrap trap = in ? wasm_call(in, S("f"), args, nargs, result, nresults) : WASM_TRAP_CALL;
    wasm_instance_free(in);
    wasm_module_free(m);
    return trap;
}

static WasmTrap run(const char *params, const char *results, const char *locals, const u8 *code,
                    usize len, const u64 *args, u64 *result) {
    return run_bytes(one_function(params, results, locals, code, len), args, (u32)strlen(params),
                     result, (u32)strlen(results), NULL);
}

// Applies one instruction to its operands. Instructions of the 0xFC group
// are 0x100 + their number.
static WasmTrap apply(u32 op, const char *in, char out, u64 a, u64 b, u64 *result) {
    u8 code[16];
    usize n = 0;
    for (u8 i = 0; in[i]; i++) code[n++] = 0x20, code[n++] = i;
    if (op >= 0x100) code[n++] = 0xFC;
    code[n++] = (u8)op;
    code[n++] = 0x0B;
    char results[2] = {out, 0};
    u64 args[2] = {a, b};
    return run(in, results, "", code, n, args, result);
}

static u64 op2(u32 op, char in, char out, u64 a, u64 b) {
    char types[3] = {in, in, 0};
    u64 result = 0xDEADBEEF;
    WasmTrap trap = apply(op, types, out, a, b, &result);
    if (trap) test_fail(__FILE__, __LINE__, "op 0x%x trapped: %s", op, wasm_trap_name(trap));
    return result;
}

static WasmTrap trap2(u32 op, char in, u64 a, u64 b) {
    char types[3] = {in, in, 0};
    u64 result;
    return apply(op, types, in, a, b, &result);
}

static u64 op1(u32 op, char in, char out, u64 a) {
    char types[2] = {in, 0};
    u64 result = 0xDEADBEEF;
    WasmTrap trap = apply(op, types, out, a, 0, &result);
    if (trap) test_fail(__FILE__, __LINE__, "op 0x%x trapped: %s", op, wasm_trap_name(trap));
    return result;
}

static WasmTrap trap1(u32 op, char in, char out, u64 a) {
    char types[2] = {in, 0};
    u64 result;
    return apply(op, types, out, a, 0, &result);
}

TEST(wasm_i32) {
    CHECK_EQ(op2(0x6A, 'i', 'i', 0xFFFFFFFF, 2), 1);          // add wraps
    CHECK_EQ(op2(0x6B, 'i', 'i', 0, 1), 0xFFFFFFFF);          // sub
    CHECK_EQ(op2(0x6C, 'i', 'i', 0x10000, 0x10000), 0);       // mul
    CHECK_EQ(op2(0x6D, 'i', 'i', (u32)-7, 2), (u32)-3);       // div_s rounds to zero
    CHECK_EQ(op2(0x6E, 'i', 'i', (u32)-7, 2), 0x7FFFFFFC);    // div_u
    CHECK_EQ(op2(0x6F, 'i', 'i', (u32)-7, 2), (u32)-1);       // rem_s takes the dividend's sign
    CHECK_EQ(op2(0x6F, 'i', 'i', 0x80000000, 0xFFFFFFFF), 0); // and does not overflow
    CHECK_EQ(op2(0x70, 'i', 'i', (u32)-7, 2), 1);             // rem_u
    CHECK_EQ(trap2(0x6D, 'i', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x6E, 'i', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x6F, 'i', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x70, 'i', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x6D, 'i', 0x80000000, 0xFFFFFFFF), WASM_TRAP_OVERFLOW);
    CHECK_EQ(op2(0x71, 'i', 'i', 0xF0F0, 0xFF00), 0xF000);
    CHECK_EQ(op2(0x72, 'i', 'i', 0xF0F0, 0xFF00), 0xFFF0);
    CHECK_EQ(op2(0x73, 'i', 'i', 0xF0F0, 0xFF00), 0x0FF0);
    CHECK_EQ(op2(0x74, 'i', 'i', 1, 33), 2);                   // shifts count modulo 32
    CHECK_EQ(op2(0x75, 'i', 'i', 0x80000000, 31), 0xFFFFFFFF); // shr_s
    CHECK_EQ(op2(0x76, 'i', 'i', 0x80000000, 31), 1);          // shr_u
    CHECK_EQ(op2(0x77, 'i', 'i', 0x80000001, 1), 3);           // rotl
    CHECK_EQ(op2(0x78, 'i', 'i', 0x80000001, 1), 0xC0000000);  // rotr
    CHECK_EQ(op2(0x77, 'i', 'i', 0x12345678, 32), 0x12345678);
    CHECK_EQ(op1(0x67, 'i', 'i', 0), 32);
    CHECK_EQ(op1(0x67, 'i', 'i', 1), 31);
    CHECK_EQ(op1(0x68, 'i', 'i', 0), 32);
    CHECK_EQ(op1(0x68, 'i', 'i', 0x80000000), 31);
    CHECK_EQ(op1(0x69, 'i', 'i', 0xFF00FF00), 16);
    CHECK_EQ(op1(0x45, 'i', 'i', 0), 1);
    CHECK_EQ(op1(0x45, 'i', 'i', 5), 0);
    CHECK_EQ(op2(0x48, 'i', 'i', (u32)-1, 1), 1); // lt_s
    CHECK_EQ(op2(0x49, 'i', 'i', (u32)-1, 1), 0); // lt_u
    CHECK_EQ(op2(0x4A, 'i', 'i', (u32)-1, 1), 0); // gt_s
    CHECK_EQ(op2(0x4B, 'i', 'i', (u32)-1, 1), 1); // gt_u
    CHECK_EQ(op2(0x4C, 'i', 'i', 3, 3), 1);
    CHECK_EQ(op2(0x4F, 'i', 'i', 3, 4), 0);
    CHECK_EQ(op2(0x46, 'i', 'i', 3, 3), 1);
    CHECK_EQ(op2(0x47, 'i', 'i', 3, 3), 0);
    CHECK_EQ(op1(0xC0, 'i', 'i', 0x80), 0xFFFFFF80); // extend8_s
    CHECK_EQ(op1(0xC1, 'i', 'i', 0x7FFF), 0x7FFF);   // extend16_s
    CHECK_EQ(op1(0xC1, 'i', 'i', 0x18000), 0xFFFF8000);
}

TEST(wasm_i64) {
    const u64 min = 0x8000000000000000ull, all = UINT64_MAX;
    CHECK(op2(0x7C, 'I', 'I', all, 2) == 1);
    CHECK(op2(0x7D, 'I', 'I', 0, 1) == all);
    CHECK(op2(0x7E, 'I', 'I', 1ull << 32, 1ull << 32) == 0);
    CHECK(op2(0x7F, 'I', 'I', (u64)-7, 2) == (u64)-3);
    CHECK(op2(0x80, 'I', 'I', (u64)-7, 2) == 0x7FFFFFFFFFFFFFFCull);
    CHECK(op2(0x81, 'I', 'I', (u64)-7, 2) == (u64)-1);
    CHECK(op2(0x81, 'I', 'I', min, all) == 0);
    CHECK(op2(0x82, 'I', 'I', (u64)-7, 2) == 1);
    CHECK_EQ(trap2(0x7F, 'I', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x80, 'I', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x81, 'I', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x82, 'I', 1, 0), WASM_TRAP_DIVIDE);
    CHECK_EQ(trap2(0x7F, 'I', min, all), WASM_TRAP_OVERFLOW);
    CHECK(op2(0x86, 'I', 'I', 1, 65) == 2);
    CHECK(op2(0x87, 'I', 'I', min, 63) == all);
    CHECK(op2(0x88, 'I', 'I', min, 63) == 1);
    CHECK(op2(0x89, 'I', 'I', min | 1, 1) == 3);
    CHECK(op2(0x8A, 'I', 'I', min | 1, 1) == (min | (min >> 1)));
    CHECK(op2(0x89, 'I', 'I', 0x123456789ABCDEFull, 64) == 0x123456789ABCDEFull);
    CHECK(op1(0x79, 'I', 'I', 0) == 64);
    CHECK(op1(0x79, 'I', 'I', 1) == 63);
    CHECK(op1(0x7A, 'I', 'I', min) == 63);
    CHECK(op1(0x7B, 'I', 'I', all) == 64);
    CHECK_EQ(op1(0x50, 'I', 'i', 0), 1);
    CHECK_EQ(op1(0x50, 'I', 'i', 1ull << 40), 0); // the high half counts
    CHECK_EQ(op2(0x53, 'I', 'i', all, 1), 1);     // lt_s
    CHECK_EQ(op2(0x54, 'I', 'i', all, 1), 0);     // lt_u
    CHECK_EQ(op2(0x51, 'I', 'i', 1ull << 32, 0), 0);
    CHECK(op1(0xC2, 'I', 'I', 0x80) == 0xFFFFFFFFFFFFFF80ull);
    CHECK(op1(0xC3, 'I', 'I', 0x8000) == 0xFFFFFFFFFFFF8000ull);
    CHECK(op1(0xC4, 'I', 'I', 0x80000000) == 0xFFFFFFFF80000000ull);
    CHECK(op1(0xAC, 'i', 'I', 0x80000000) == 0xFFFFFFFF80000000ull); // extend_i32_s
    CHECK(op1(0xAD, 'i', 'I', 0x80000000) == 0x80000000ull);         // extend_i32_u
    CHECK_EQ(op1(0xA7, 'I', 'i', 0x1234567890ull), 0x34567890);      // wrap
}

TEST(wasm_floats) {
    CHECK(to_f32(op2(0x92, 'f', 'f', F32(1.5f), F32(2.25f))) == 3.75f);
    CHECK(to_f32(op2(0x95, 'f', 'f', F32(1), F32(0))) == (f32)INFINITY);
    CHECK(isnan(to_f32(op2(0x95, 'f', 'f', F32(0), F32(0)))));
    CHECK(to_f64(op2(0xA3, 'F', 'F', F64(-1), F64(0))) == -(f64)INFINITY);
    CHECK(to_f64(op2(0xA1, 'F', 'F', F64(0.5), F64(2))) == -1.5);
    CHECK(to_f64(op2(0xA2, 'F', 'F', F64(1e200), F64(1e200))) == (f64)INFINITY);
    // min and max: a NaN wins, and the zeros are ordered.
    CHECK(isnan(to_f64(op2(0xA4, 'F', 'F', F64(NAN), F64(1)))));
    CHECK(isnan(to_f32(op2(0x97, 'f', 'f', F32(1), F32(NAN)))));
    CHECK(op2(0xA4, 'F', 'F', F64(0.0), F64(-0.0)) == F64(-0.0));
    CHECK(op2(0xA5, 'F', 'F', F64(-0.0), F64(0.0)) == F64(0.0));
    CHECK(op2(0x96, 'f', 'f', F32(0.0f), F32(-0.0f)) == F32(-0.0f));
    CHECK(to_f32(op2(0x96, 'f', 'f', F32(2), F32(-3))) == -3);
    // nearest rounds halves to even.
    CHECK(to_f64(op1(0x9E, 'F', 'F', F64(2.5))) == 2.0);
    CHECK(to_f64(op1(0x9E, 'F', 'F', F64(3.5))) == 4.0);
    CHECK(op1(0x9E, 'F', 'F', F64(-0.4)) == F64(-0.0));
    CHECK(to_f32(op1(0x90, 'f', 'f', F32(0.5f))) == 0.0f);
    CHECK(to_f32(op1(0x8D, 'f', 'f', F32(1.25f))) == 2.0f);
    CHECK(to_f32(op1(0x8E, 'f', 'f', F32(-1.25f))) == -2.0f);
    CHECK(to_f32(op1(0x8F, 'f', 'f', F32(-1.75f))) == -1.0f);
    CHECK(to_f64(op1(0x9F, 'F', 'F', F64(9))) == 3.0);
    CHECK(isnan(to_f64(op1(0x9F, 'F', 'F', F64(-1)))));
    // abs, neg and copysign are operations on bits, NaN included.
    CHECK(op1(0x8B, 'f', 'f', 0xFFC00001u) == 0x7FC00001u);
    CHECK(op1(0x8C, 'f', 'f', 0x7FC00001u) == 0xFFC00001u);
    CHECK(op1(0x99, 'F', 'F', F64(-2.5)) == F64(2.5));
    CHECK(op1(0x9A, 'F', 'F', F64(0.0)) == F64(-0.0));
    CHECK(op2(0x98, 'f', 'f', F32(3), F32(-0.0f)) == F32(-3));
    CHECK(op2(0xA6, 'F', 'F', F64(-3), F64(1)) == F64(3));
    // Comparisons: everything is false with a NaN, except "not equal".
    CHECK_EQ(op2(0x5D, 'f', 'i', F32(1), F32(2)), 1);
    CHECK_EQ(op2(0x5B, 'f', 'i', F32(NAN), F32(NAN)), 0);
    CHECK_EQ(op2(0x5C, 'f', 'i', F32(NAN), F32(NAN)), 1);
    CHECK_EQ(op2(0x66, 'F', 'i', F64(NAN), F64(1)), 0);
    CHECK_EQ(op2(0x61, 'F', 'i', F64(0.0), F64(-0.0)), 1);
    CHECK_EQ(op2(0x65, 'F', 'i', F64(2), F64(2)), 1);
}

TEST(wasm_conversions) {
    // To integers: toward zero, trapping outside the range.
    CHECK_EQ(op1(0xA8, 'f', 'i', F32(-3.9f)), (u32)-3);
    CHECK_EQ(op1(0xAA, 'F', 'i', F64(-2147483648.9)), 0x80000000);
    CHECK_EQ(op1(0xAA, 'F', 'i', F64(2147483647.9)), 0x7FFFFFFF);
    CHECK_EQ(trap1(0xAA, 'F', 'i', F64(2147483648.0)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(trap1(0xAA, 'F', 'i', F64(-2147483649.0)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(trap1(0xAA, 'F', 'i', F64(NAN)), WASM_TRAP_CONVERSION);
    CHECK_EQ(trap1(0xA8, 'f', 'i', F32(2147483648.0f)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(op1(0xA8, 'f', 'i', F32(-2147483648.0f)), 0x80000000);
    CHECK_EQ(op1(0xAB, 'F', 'i', F64(4294967295.5)), 0xFFFFFFFF);
    CHECK_EQ(op1(0xAB, 'F', 'i', F64(-0.9)), 0);
    CHECK_EQ(trap1(0xAB, 'F', 'i', F64(-1.0)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(trap1(0xA9, 'f', 'i', F32(4294967296.0f)), WASM_TRAP_OVERFLOW);
    CHECK(op1(0xB0, 'F', 'I', F64(-9223372036854775808.0)) == 0x8000000000000000ull);
    CHECK_EQ(trap1(0xB0, 'F', 'I', F64(9223372036854775808.0)), WASM_TRAP_OVERFLOW);
    CHECK(op1(0xB1, 'F', 'I', F64(18446744073709549568.0)) == 0xFFFFFFFFFFFFF800ull);
    CHECK_EQ(trap1(0xB1, 'F', 'I', F64(18446744073709551616.0)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(trap1(0xAE, 'f', 'I', F32(INFINITY)), WASM_TRAP_OVERFLOW);
    CHECK_EQ(trap1(0xAF, 'f', 'I', F32(NAN)), WASM_TRAP_CONVERSION);
    // The saturating ones never trap.
    CHECK_EQ(op1(0x100, 'f', 'i', F32(NAN)), 0);
    CHECK_EQ(op1(0x100, 'f', 'i', F32(1e20f)), 0x7FFFFFFF);
    CHECK_EQ(op1(0x100, 'f', 'i', F32(-1e20f)), 0x80000000);
    CHECK_EQ(op1(0x101, 'f', 'i', F32(-5)), 0);
    CHECK_EQ(op1(0x101, 'f', 'i', F32(1e20f)), 0xFFFFFFFF);
    CHECK_EQ(op1(0x102, 'F', 'i', F64(-7.9)), (u32)-7);
    CHECK_EQ(op1(0x103, 'F', 'i', F64(INFINITY)), 0xFFFFFFFF);
    CHECK(op1(0x104, 'f', 'I', F32(-INFINITY)) == 0x8000000000000000ull);
    CHECK(op1(0x105, 'f', 'I', F32(INFINITY)) == UINT64_MAX);
    CHECK(op1(0x106, 'F', 'I', F64(1e300)) == 0x7FFFFFFFFFFFFFFFull);
    CHECK(op1(0x106, 'F', 'I', F64(-42.7)) == (u64)-42);
    CHECK(op1(0x107, 'F', 'I', F64(NAN)) == 0);
    // From integers.
    CHECK(to_f32(op1(0xB2, 'i', 'f', (u32)-2)) == -2.0f);
    CHECK(to_f32(op1(0xB3, 'i', 'f', 0xFFFFFFFF)) == 4294967296.0f);
    CHECK(to_f32(op1(0xB4, 'I', 'f', (u64)-5)) == -5.0f);
    CHECK(to_f32(op1(0xB5, 'I', 'f', UINT64_MAX)) == 18446744073709551616.0f);
    CHECK(to_f64(op1(0xB7, 'i', 'F', 0x80000000)) == -2147483648.0);
    CHECK(to_f64(op1(0xB8, 'i', 'F', 0x80000000)) == 2147483648.0);
    CHECK(to_f64(op1(0xB9, 'I', 'F', (u64)-1)) == -1.0);
    CHECK(to_f64(op1(0xBA, 'I', 'F', 1ull << 63)) == 9223372036854775808.0);
    CHECK(to_f64(op1(0xBB, 'f', 'F', F32(0.5f))) == 0.5);
    CHECK(to_f32(op1(0xB6, 'F', 'f', F64(1e300))) == (f32)INFINITY);
    CHECK(to_f32(op1(0xB6, 'F', 'f', F64(0.25))) == 0.25f);
    // Reinterpretations keep the bits.
    CHECK_EQ(op1(0xBC, 'f', 'i', F32(1.0f)), 0x3F800000);
    CHECK(op1(0xBD, 'F', 'I', F64(1.0)) == 0x3FF0000000000000ull);
    CHECK(to_f32(op1(0xBE, 'i', 'f', 0x40000000)) == 2.0f);
    CHECK(to_f64(op1(0xBF, 'I', 'F', 0x4000000000000000ull)) == 2.0);
}

TEST(wasm_control) {
    u64 r = 0;
    u64 args[2] = {10, 0};
    // The sum 1..n with a loop: local 1 is the total.
    //   block loop  n == 0 -> out;  total += n;  n -= 1;  again  end end  total
    CHECK_EQ(run("i", "i", "i",
                 CODE(0x02, 0x40, 0x03, 0x40, 0x20, 0x00, 0x45, 0x0D, 0x01, 0x20, 0x01, 0x20, 0x00,
                      0x6A, 0x21, 0x01, 0x20, 0x00, 0x41, 0x01, 0x6B, 0x21, 0x00, 0x0C, 0x00, 0x0B,
                      0x0B, 0x20, 0x01, 0x0B),
                 args, &r),
             WASM_OK);
    CHECK_EQ(r, 55);
    // if / else with a result.
    for (u64 x = 0; x < 2; x++) {
        CHECK_EQ(run("i", "i", "",
                     CODE(0x20, 0x00, 0x04, 0x7F, 0x41, 0x07, 0x05, 0x41, 0x09, 0x0B, 0x0B), &x,
                     &r),
                 WASM_OK);
        CHECK_EQ(r, x ? 7 : 9);
    }
    // if without else, falling through.
    for (u64 x = 0; x < 2; x++) {
        CHECK_EQ(run("i", "i", "i",
                     CODE(0x20, 0x00, 0x04, 0x40, 0x41, 0x05, 0x21, 0x01, 0x0B, 0x20, 0x01, 0x0B),
                     &x, &r),
                 WASM_OK);
        CHECK_EQ(r, x ? 5 : 0);
    }
    // br_table: 0 -> 10, 1 -> 20, anything else -> 30.
    for (u64 x = 0; x < 5; x++) {
        CHECK_EQ(
            run("i", "i", "",
                CODE(0x02, 0x40, 0x02, 0x40, 0x02, 0x40, 0x20, 0x00, 0x0E, 0x02, 0x00, 0x01, 0x02,
                     0x0B, 0x41, 0x0A, 0x0F, 0x0B, 0x41, 0x14, 0x0F, 0x0B, 0x41, 0x1E, 0x0B),
                &x, &r),
            WASM_OK);
        CHECK_EQ(r, x == 0 ? 10 : x == 1 ? 20 : 30);
    }
    // A branch out of a block carries its result and drops what is above
    // the block's base: (block (result i32) 1 2 3 br 0) leaves 3.
    CHECK_EQ(run("", "i", "",
                 CODE(0x02, 0x7F, 0x41, 0x01, 0x41, 0x02, 0x41, 0x03, 0x0C, 0x00, 0x0B, 0x0B), NULL,
                 &r),
             WASM_OK);
    CHECK_EQ(r, 3);
    // select, plain and typed.
    for (u64 x = 0; x < 2; x++) {
        CHECK_EQ(run("i", "i", "", CODE(0x41, 0x0B, 0x41, 0x16, 0x20, 0x00, 0x1B, 0x0B), &x, &r),
                 WASM_OK);
        CHECK_EQ(r, x ? 11 : 22);
        CHECK_EQ(run("i", "I", "", CODE(0x42, 0x0B, 0x42, 0x16, 0x20, 0x00, 0x1C, 0x01, 0x7E, 0x0B),
                     &x, &r),
                 WASM_OK);
        CHECK_EQ(r, x ? 11 : 22);
    }
    // Early return from inside nested blocks, with a value on the stack below.
    CHECK_EQ(run("", "i", "",
                 CODE(0x41, 0x01, 0x02, 0x40, 0x03, 0x40, 0x41, 0x2A, 0x0F, 0x0B, 0x0B, 0x0B), NULL,
                 &r),
             WASM_OK);
    CHECK_EQ(r, 42);
    CHECK_EQ(run("", "", "", CODE(0x00, 0x0B), NULL, &r), WASM_TRAP_UNREACHABLE);
    // Code after unreachable is checked loosely but still checked.
    CHECK_EQ(run("", "i", "", CODE(0x00, 0x6A, 0x0B), NULL, &r), WASM_TRAP_UNREACHABLE);
}

TEST(wasm_multi_value) {
    // A function that returns two values, and a block typed by a function
    // type: (i32 i32) -> (i32).
    WasmBuild b = {0};
    u32 pair = wb_type(&b, "i", "ii"), join = wb_type(&b, "ii", "i"), top = wb_type(&b, "i", "i");
    u32 f_pair = wb_func(&b, pair, "", CODE(0x20, 0x00, 0x20, 0x00, 0x41, 0x01, 0x6A, 0x0B));
    // call pair; block (type join) i32.mul end
    u8 code[] = {0x20, 0x00, 0x10, (u8)f_pair, 0x02, (u8)join, 0x6C, 0x0B, 0x0B};
    u32 f = wb_func(&b, top, "", code, sizeof code);
    wb_export(&b, "f", 0, f);
    wb_export(&b, "pair", 0, f_pair);
    ByteBuf bytes = wb_finish(&b);
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    WasmInstance *in = wasm_instantiate(m, NULL, 0, NULL, NULL, NULL, 0);
    u64 arg = 6, out[2] = {0};
    CHECK_EQ(wasm_call(in, S("f"), &arg, 1, out, 1), WASM_OK);
    CHECK_EQ(out[0], 42);
    CHECK_EQ(wasm_call(in, S("pair"), &arg, 1, out, 2), WASM_OK);
    CHECK_EQ(out[0], 6);
    CHECK_EQ(out[1], 7);
    // Asked with the wrong counts, or for what is not there.
    CHECK_EQ(wasm_call(in, S("pair"), &arg, 1, out, 1), WASM_TRAP_CALL);
    CHECK_EQ(wasm_call(in, S("f"), &arg, 0, out, 1), WASM_TRAP_CALL);
    CHECK_EQ(wasm_call(in, S("nothing"), &arg, 1, out, 1), WASM_TRAP_CALL);
    u32 params, results;
    CHECK(wasm_exports(m, S("pair"), &params, &results) && params == 1 && results == 2);
    CHECK(!wasm_exports(m, S("memory"), NULL, NULL));
    wasm_instance_free(in);
    wasm_module_free(m);
    array_free(&bytes);
}

TEST(wasm_memory) {
    u64 r = 0, args[2];
    // store then load, every width: (addr, value) -> value read back.
    static const struct {
        u8 store, load;
        const char *type;
        u64 value, expect;
    } cases[] = {
        {0x36, 0x28, "ii", 0xDEADBEEF, 0xDEADBEEF},
        {0x3A, 0x2C, "ii", 0x1FF, 0xFFFFFFFF},   // store8, load8_s
        {0x3A, 0x2D, "ii", 0x1FF, 0xFF},         // load8_u
        {0x3B, 0x2E, "ii", 0x18000, 0xFFFF8000}, // store16, load16_s
        {0x3B, 0x2F, "ii", 0x18000, 0x8000},     // load16_u
        {0x37, 0x29, "iI", 0x1122334455667788ull, 0x1122334455667788ull},
        {0x3C, 0x30, "iI", 0x80, 0xFFFFFFFFFFFFFF80ull}, // i64.store8, load8_s
        {0x3C, 0x31, "iI", 0x180, 0x80},
        {0x3D, 0x32, "iI", 0x8000, 0xFFFFFFFFFFFF8000ull}, // store16, load16_s
        {0x3D, 0x33, "iI", 0x18000, 0x8000},
        {0x3E, 0x34, "iI", 0x80000000, 0xFFFFFFFF80000000ull}, // store32, load32_s
        {0x3E, 0x35, "iI", 0x180000000ull, 0x80000000},
        {0x38, 0x2A, "if", 0x3FC00000, 0x3FC00000}, // f32
        {0x39, 0x2B, "iF", 0x3FF8000000000000ull, 0x3FF8000000000000ull},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        u8 code[] = {0x20, 0x00, 0x20,          0x01, cases[i].store, 0x00, 0x00,
                     0x20, 0x00, cases[i].load, 0x00, 0x00,           0x0B};
        char result[2] = {cases[i].type[1], 0};
        args[0] = 100 + i, args[1] = cases[i].value;
        CHECK_EQ(run(cases[i].type, result, "", code, sizeof code, args, &r), WASM_OK);
        if (r != cases[i].expect)
            test_fail(__FILE__, __LINE__, "case %zu: %llx", i, (unsigned long long)r);
    }
    // The last four bytes can be read; one further cannot, and neither can an
    // address that only an offset pushes out.
    args[0] = 65532;
    CHECK_EQ(run("i", "i", "", CODE(0x20, 0x00, 0x28, 0x02, 0x00, 0x0B), args, &r), WASM_OK);
    args[0] = 65533;
    CHECK_EQ(run("i", "i", "", CODE(0x20, 0x00, 0x28, 0x02, 0x00, 0x0B), args, &r),
             WASM_TRAP_MEMORY);
    args[0] = 0xFFFFFFFF;
    CHECK_EQ(run("i", "i", "", CODE(0x20, 0x00, 0x2D, 0x00, 0x00, 0x0B), args, &r),
             WASM_TRAP_MEMORY);
    args[0] = 0xFFFFFFFF; // + offset 0xFFFFFFFF: no wrapping around
    CHECK_EQ(run("i", "i", "", CODE(0x20, 0x00, 0x2D, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x0B),
                 args, &r),
             WASM_TRAP_MEMORY);
    args[0] = 65535, args[1] = 7;
    CHECK_EQ(run("ii", "", "", CODE(0x20, 0x00, 0x20, 0x01, 0x3B, 0x00, 0x00, 0x0B), args, &r),
             WASM_TRAP_MEMORY);
    // size, grow up to the maximum of two pages, then -1; new memory is zero
    // and reachable.
    CHECK_EQ(run("", "i", "", CODE(0x3F, 0x00, 0x0B), NULL, &r), WASM_OK);
    CHECK_EQ(r, 1);
    args[0] = 1;
    CHECK_EQ(run("i", "i", "",
                 CODE(0x20, 0x00, 0x40, 0x00, 0x1A, 0x41, 0x00, 0x40, 0x00, 0x1A, 0x20, 0x00, 0x40,
                      0x00, 0x0B),
                 args, &r),
             WASM_OK);
    CHECK_EQ(r, 0xFFFFFFFF);
    // grow by one, write at 100000, read it back.
    CHECK_EQ(run("i", "i", "",
                 CODE(0x20, 0x00, 0x40, 0x00, 0x1A, 0x41, 0xA0, 0x8D, 0x06, 0x41, 0x2A, 0x36, 0x02,
                      0x00, 0x41, 0xA0, 0x8D, 0x06, 0x28, 0x02, 0x00, 0x0B),
                 args, &r),
             WASM_OK);
    CHECK_EQ(r, 42);
}

TEST(wasm_bulk_memory_and_data) {
    WasmBuild b = {0};
    u32 none = wb_type(&b, "", ""), three = wb_type(&b, "iii", ""), get = wb_type(&b, "i", "i");
    wb_memory(&b, 1, 1);
    wb_data(&b, 8, "abcdef", 6);
    u32 passive = wb_passive_data(&b, "XYZ", 3);
    u32 copy = wb_func(&b, three, "",
                       CODE(0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xFC, 0x0A, 0x00, 0x00, 0x0B));
    u32 fill =
        wb_func(&b, three, "", CODE(0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xFC, 0x0B, 0x00, 0x0B));
    u8 init_code[] = {0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xFC, 0x08, (u8)passive, 0x00, 0x0B};
    u32 init = wb_func(&b, three, "", init_code, sizeof init_code);
    u8 drop_code[] = {0xFC, 0x09, (u8)passive, 0x0B};
    u32 drop = wb_func(&b, none, "", drop_code, sizeof drop_code);
    u32 peek = wb_func(&b, get, "", CODE(0x20, 0x00, 0x2D, 0x00, 0x00, 0x0B));
    wb_export(&b, "copy", 0, copy);
    wb_export(&b, "fill", 0, fill);
    wb_export(&b, "init", 0, init);
    wb_export(&b, "drop", 0, drop);
    wb_export(&b, "peek", 0, peek);
    ByteBuf bytes = wb_finish(&b);
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    WasmInstance *in = wasm_instantiate(m, NULL, 0, NULL, NULL, error, sizeof error);
    CHECK(in != NULL);
    CHECK(!memcmp(wasm_memory(in, 8, 6), "abcdef", 6));
    // Overlapping copy, forward: "abcdef" at 8 -> 10.
    u64 a[3] = {10, 8, 6};
    CHECK_EQ(wasm_call(in, S("copy"), a, 3, NULL, 0), WASM_OK);
    CHECK(!memcmp(wasm_memory(in, 8, 8), "ababcdef", 8));
    a[0] = 65530, a[1] = 0, a[2] = 7;
    CHECK_EQ(wasm_call(in, S("copy"), a, 3, NULL, 0), WASM_TRAP_MEMORY);
    a[0] = 0, a[1] = 65530, a[2] = 7;
    CHECK_EQ(wasm_call(in, S("copy"), a, 3, NULL, 0), WASM_TRAP_MEMORY);
    a[0] = 65536, a[1] = 0, a[2] = 0; // nothing, at the very end: allowed
    CHECK_EQ(wasm_call(in, S("copy"), a, 3, NULL, 0), WASM_OK);
    a[0] = 20, a[1] = 0x141, a[2] = 4; // the value is one byte
    CHECK_EQ(wasm_call(in, S("fill"), a, 3, NULL, 0), WASM_OK);
    CHECK(!memcmp(wasm_memory(in, 20, 5), "AAAA\0", 5));
    a[0] = 65535, a[2] = 2;
    CHECK_EQ(wasm_call(in, S("fill"), a, 3, NULL, 0), WASM_TRAP_MEMORY);
    a[0] = 30, a[1] = 1, a[2] = 2; // "YZ"
    CHECK_EQ(wasm_call(in, S("init"), a, 3, NULL, 0), WASM_OK);
    CHECK(!memcmp(wasm_memory(in, 30, 2), "YZ", 2));
    a[1] = 2;
    CHECK_EQ(wasm_call(in, S("init"), a, 3, NULL, 0), WASM_TRAP_MEMORY); // past the segment
    CHECK_EQ(wasm_call(in, S("drop"), NULL, 0, NULL, 0), WASM_OK);
    a[1] = 0, a[2] = 1;
    CHECK_EQ(wasm_call(in, S("init"), a, 3, NULL, 0), WASM_TRAP_MEMORY); // dropped
    a[2] = 0;
    CHECK_EQ(wasm_call(in, S("init"), a, 3, NULL, 0), WASM_OK);
    // What the host can reach of the memory.
    CHECK(wasm_memory(in, 65536, 0) != NULL);
    CHECK(wasm_memory(in, 65536, 1) == NULL);
    CHECK(wasm_memory(in, 0xFFFFFFFF, 0xFFFFFFFF) == NULL);
    CHECK_EQ(wasm_memory_pages(in), 1);
    wasm_instance_free(in);
    wasm_module_free(m);
    array_free(&bytes);

    // A data segment that does not fit stops the instantiation.
    b = (WasmBuild){0};
    wb_memory(&b, 1, 1);
    wb_data(&b, 65534, "abc", 3);
    bytes = wb_finish(&b);
    m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK(m != NULL);
    CHECK(wasm_instantiate(m, NULL, 0, NULL, NULL, error, sizeof error) == NULL);
    CHECK(strstr(error, "does not fit") != NULL);
    wasm_module_free(m);
    array_free(&bytes);
}

TEST(wasm_calls_tables_globals) {
    WasmBuild b = {0};
    u32 unary = wb_type(&b, "i", "i"), binary = wb_type(&b, "ii", "i"), none = wb_type(&b, "", "");
    wb_table(&b, 4);
    u32 counter = wb_global(&b, 'i', true, 5);
    u32 fixed = wb_global(&b, 'I', false, -2);
    // fib(n) = n < 2 ? n : fib(n-1) + fib(n-2)
    u8 fib_code[] = {0x20, 0x00, 0x41, 0x02, 0x48, 0x04, 0x7F, 0x20, 0x00,
                     0x05, 0x20, 0x00, 0x41, 0x01, 0x6B, 0x10, 0x00, 0x20,
                     0x00, 0x41, 0x02, 0x6B, 0x10, 0x00, 0x6A, 0x0B, 0x0B};
    u32 fib = wb_func(&b, unary, "", fib_code, sizeof fib_code);
    CHECK_EQ(fib, 0);
    u32 twice = wb_func(&b, unary, "", CODE(0x20, 0x00, 0x41, 0x02, 0x6C, 0x0B));
    u32 add = wb_func(&b, binary, "", CODE(0x20, 0x00, 0x20, 0x01, 0x6A, 0x0B));
    // via(index, x) = table[index](x), as a function of one argument.
    u8 via_code[] = {0x20, 0x01, 0x20, 0x00, 0x11, (u8)unary, 0x00, 0x0B};
    u32 via = wb_func(&b, binary, "", via_code, sizeof via_code);
    // bump(): the global goes up by one, and is returned.
    u8 bump_code[] = {0x23, (u8)counter, 0x41, 0x01,        0x6A,
                      0x24, (u8)counter, 0x23, (u8)counter, 0x0B};
    u32 bump = wb_func(&b, wb_type(&b, "", "i"), "", bump_code, sizeof bump_code);
    u8 fixed_code[] = {0x23, (u8)fixed, 0x0B};
    u32 get_fixed = wb_func(&b, wb_type(&b, "", "I"), "", fixed_code, sizeof fixed_code);
    u8 forever_code[] = {0x10, 0x06, 0x0B}; // calls itself
    u32 forever = wb_func(&b, none, "", forever_code, sizeof forever_code);
    CHECK_EQ(forever, 6);
    u8 start_code[] = {0x41, 0xE4, 0x00, 0x24, (u8)counter, 0x0B}; // counter = 100
    b.start = wb_func(&b, none, "", start_code, sizeof start_code);
    b.has_start = true;
    u32 entries[] = {twice, fib, add};
    wb_elem(&b, 0, entries, 3);
    wb_export(&b, "fib", 0, fib);
    wb_export(&b, "via", 0, via);
    wb_export(&b, "bump", 0, bump);
    wb_export(&b, "fixed", 0, get_fixed);
    wb_export(&b, "forever", 0, forever);
    ByteBuf bytes = wb_finish(&b);
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    WasmInstance *in = wasm_instantiate(m, NULL, 0, NULL, NULL, error, sizeof error);
    CHECK(in != NULL);
    u64 a[2] = {20, 0}, r = 0;
    CHECK_EQ(wasm_call(in, S("fib"), a, 1, &r, 1), WASM_OK);
    CHECK_EQ(r, 6765);
    a[0] = 0, a[1] = 21;
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_OK);
    CHECK_EQ(r, 42);
    a[0] = 1, a[1] = 10;
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_OK);
    CHECK_EQ(r, 55);
    a[0] = 2; // add takes two arguments
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_TRAP_SIGNATURE);
    a[0] = 3; // empty
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_TRAP_TABLE);
    a[0] = 4; // outside
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_TRAP_TABLE);
    a[0] = 0xFFFFFFFF;
    CHECK_EQ(wasm_call(in, S("via"), a, 2, &r, 1), WASM_TRAP_TABLE);
    // The start function ran: the counter starts at 100.
    CHECK_EQ(wasm_call(in, S("bump"), NULL, 0, &r, 1), WASM_OK);
    CHECK_EQ(r, 101);
    CHECK_EQ(wasm_call(in, S("bump"), NULL, 0, &r, 1), WASM_OK);
    CHECK_EQ(r, 102);
    CHECK_EQ(wasm_call(in, S("fixed"), NULL, 0, &r, 1), WASM_OK);
    CHECK(r == (u64)-2);
    // Endless recursion ends at the depth limit, and the instance survives it.
    CHECK_EQ(wasm_call(in, S("forever"), NULL, 0, NULL, 0), WASM_TRAP_STACK);
    CHECK_EQ(wasm_call(in, S("bump"), NULL, 0, &r, 1), WASM_OK);
    CHECK_EQ(r, 103);
    wasm_instance_free(in);

    // A lower limit on the depth: fib(20) needs 20 frames.
    WasmLimits limits = wasm_default_limits();
    limits.max_depth = 10;
    in = wasm_instantiate(m, NULL, 0, NULL, &limits, error, sizeof error);
    a[0] = 20;
    CHECK_EQ(wasm_call(in, S("fib"), a, 1, &r, 1), WASM_TRAP_STACK);
    a[0] = 8;
    CHECK_EQ(wasm_call(in, S("fib"), a, 1, &r, 1), WASM_OK);
    CHECK_EQ(r, 21);
    wasm_instance_free(in);
    // A table larger than allowed.
    limits = wasm_default_limits();
    limits.max_table = 2;
    CHECK(wasm_instantiate(m, NULL, 0, NULL, &limits, error, sizeof error) == NULL);
    wasm_module_free(m);
    array_free(&bytes);
}

TEST(wasm_fuel_and_limits) {
    // loop br 0 end
    ByteBuf bytes = one_function("", "", "", CODE(0x03, 0x40, 0x0C, 0x00, 0x0B, 0x0B));
    WasmModule *m = wasm_parse(bytes.items, bytes.len, NULL, 0);
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 100000;
    WasmInstance *in = wasm_instantiate(m, NULL, 0, NULL, &limits, NULL, 0);
    CHECK_EQ(wasm_call(in, S("f"), NULL, 0, NULL, 0), WASM_TRAP_FUEL);
    CHECK_EQ(wasm_fuel(in), 0);
    CHECK_EQ(wasm_call(in, S("f"), NULL, 0, NULL, 0), WASM_TRAP_FUEL);
    wasm_instance_free(in);
    wasm_module_free(m);
    array_free(&bytes);

    // Fuel is refilled by the host, and a short function uses little of it.
    bytes = one_function("i", "i", "", CODE(0x20, 0x00, 0x0B));
    m = wasm_parse(bytes.items, bytes.len, NULL, 0);
    limits.fuel = 0;
    in = wasm_instantiate(m, NULL, 0, NULL, &limits, NULL, 0);
    u64 x = 9, r = 0;
    CHECK_EQ(wasm_call(in, S("f"), &x, 1, &r, 1), WASM_TRAP_FUEL);
    wasm_set_fuel(in, 10);
    CHECK_EQ(wasm_call(in, S("f"), &x, 1, &r, 1), WASM_OK);
    CHECK_EQ(r, 9);
    CHECK_EQ(wasm_fuel(in), 8);
    wasm_instance_free(in);
    wasm_module_free(m);
    array_free(&bytes);

    // A huge memory.fill costs fuel in proportion.
    bytes = one_function("", "", "",
                         CODE(0x03, 0x40, 0x41, 0x00, 0x41, 0x00, 0x41, 0x80, 0x80, 0x04, 0xFC,
                              0x0B, 0x00, 0x0C, 0x00, 0x0B, 0x0B));
    m = wasm_parse(bytes.items, bytes.len, NULL, 0);
    limits.fuel = 1000000;
    in = wasm_instantiate(m, NULL, 0, NULL, &limits, NULL, 0);
    CHECK_EQ(wasm_call(in, S("f"), NULL, 0, NULL, 0), WASM_TRAP_FUEL);
    wasm_instance_free(in);

    // More memory than allowed: refused when instantiated.
    limits = wasm_default_limits();
    limits.max_pages = 0;
    char error[200];
    CHECK(wasm_instantiate(m, NULL, 0, NULL, &limits, error, sizeof error) == NULL);
    CHECK(strstr(error, "memory") != NULL);
    wasm_module_free(m);
    array_free(&bytes);

    // Many locals in every frame: the value stack runs out before the depth.
    WasmBuild b = {0};
    ByteBuf body = {0};
    wb_u32(&body, 1);
    wb_u32(&body, 5000);
    wb_byte(&body, 0x7E);
    wb_bytes(&body, (const u8[]){0x10, 0x00, 0x0B}, 3);
    wb_u32(&b.funcs, wb_type(&b, "", ""));
    wb_u32(&b.code, (u32)body.len);
    wb_bytes(&b.code, body.items, body.len);
    b.func_count = 1;
    wb_export(&b, "f", 0, 0);
    bytes = wb_finish(&b);
    array_free(&body);
    m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    limits = wasm_default_limits();
    limits.max_depth = 1000000;
    limits.max_values = 20000;
    in = wasm_instantiate(m, NULL, 0, NULL, &limits, NULL, 0);
    CHECK_EQ(wasm_call(in, S("f"), NULL, 0, NULL, 0), WASM_TRAP_STACK);
    wasm_instance_free(in);
    wasm_module_free(m);
    array_free(&bytes);
}

typedef struct HostLog {
    u64 sum;
    u32 calls;
    char seen[32];
} HostLog;

static WasmTrap host_add(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    HostLog *log = user;
    log->calls++;
    log->sum += args[0] + args[1];
    *result = 0xAAAAAAAA00000000ull | (u32)(args[0] + args[1]); // the high half must not leak
    return WASM_OK;
}

static WasmTrap host_peek(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    HostLog *log = user;
    const u8 *bytes = wasm_memory(inst, (u32)args[0], (u32)args[1]);
    if (!bytes || args[1] >= sizeof log->seen) return WASM_TRAP_HOST;
    memcpy(log->seen, bytes, args[1]);
    // A host function cannot start the module again from inside.
    return wasm_call(inst, S("f"), NULL, 0, NULL, 0) == WASM_TRAP_CALL ? WASM_OK : WASM_TRAP_HOST;
}

TEST(wasm_imports) {
    WasmBuild b = {0};
    u32 binary = wb_type(&b, "ii", "i"), say = wb_type(&b, "ii", ""), none = wb_type(&b, "", "");
    u32 add = wb_import(&b, "env", "add", binary), peek = wb_import(&b, "env", "peek", say);
    wb_memory(&b, 1, 1);
    wb_data(&b, 4, "hello", 5);
    // f(): peek(4, 5); g(a, b) = add(a, b) + 1; far(): peek(65534, 5)
    u8 f_code[] = {0x41, 0x04, 0x41, 0x05, 0x10, (u8)peek, 0x0B};
    u8 g_code[] = {0x20, 0x00, 0x20, 0x01, 0x10, (u8)add, 0x41, 0x01, 0x6A, 0x0B};
    u8 far_code[] = {0x41, 0xFE, 0xFF, 0x03, 0x41, 0x05, 0x10, (u8)peek, 0x0B};
    wb_export(&b, "f", 0, wb_func(&b, none, "", f_code, sizeof f_code));
    wb_export(&b, "g", 0, wb_func(&b, binary, "", g_code, sizeof g_code));
    wb_export(&b, "far", 0, wb_func(&b, none, "", far_code, sizeof far_code));
    wb_export(&b, "add", 0, add); // an import can be exported again
    ByteBuf bytes = wb_finish(&b);
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));

    HostLog log = {0};
    WasmImport imports[] = {{"env", "peek", "ii:", host_peek}, {"env", "add", "ii:i", host_add}};
    WasmInstance *in = wasm_instantiate(m, imports, 2, &log, NULL, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    u64 a[2] = {40, 1}, r = 0;
    CHECK_EQ(wasm_call(in, S("g"), a, 2, &r, 1), WASM_OK);
    CHECK_EQ(r, 42);
    CHECK_EQ(log.calls, 1);
    CHECK_EQ(wasm_call(in, S("add"), a, 2, &r, 1), WASM_OK);
    CHECK_EQ(r, 41);
    CHECK_EQ(wasm_call(in, S("f"), NULL, 0, NULL, 0), WASM_OK);
    CHECK_STR(str_from_cstr(log.seen), S("hello"));
    CHECK_EQ(wasm_call(in, S("far"), NULL, 0, NULL, 0), WASM_TRAP_HOST);
    wasm_instance_free(in);

    // Missing, and of another type.
    CHECK(wasm_instantiate(m, imports, 1, &log, NULL, error, sizeof error) == NULL);
    CHECK(strstr(error, "env.add") != NULL);
    WasmImport wrong[] = {{"env", "peek", "ii:", host_peek}, {"env", "add", "iI:i", host_add}};
    CHECK(wasm_instantiate(m, wrong, 2, &log, NULL, error, sizeof error) == NULL);
    CHECK(strstr(error, "another type") != NULL);
    WasmImport wrong2[] = {{"env", "peek", "ii:i", host_peek}, {"env", "add", "ii:i", host_add}};
    CHECK(wasm_instantiate(m, wrong2, 2, &log, NULL, error, sizeof error) == NULL);
    wasm_module_free(m);
    array_free(&bytes);
}

// A host function that suspends each time it is called, and counts the calls.
static WasmTrap host_ask(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    u32 *asked = user;
    *asked += 1;
    *result = args[0]; // not what the module gets: wasm_resume's value is
    return WASM_SUSPENDED;
}

// ask(i32) -> i32 imported; f(a) = inner(a) + ask(100), inner(a) = ask(a) * 2;
// bare() = ask(7), exported as the import itself too.
static WasmModule *asking_module(ByteBuf *bytes, bool with_start) {
    WasmBuild b = {0};
    u32 unary = wb_type(&b, "i", "i"), none = wb_type(&b, "", "");
    u32 ask = wb_import(&b, "env", "ask", unary);
    u8 inner_code[] = {0x20, 0x00, 0x10, (u8)ask, 0x41, 0x02, 0x6C, 0x0B};
    u32 inner = wb_func(&b, unary, "", inner_code, sizeof inner_code);
    u8 f_code[] = {0x20, 0x00, 0x10, (u8)inner, 0x41, 0xE4, 0x00, 0x10, (u8)ask, 0x6A, 0x0B};
    wb_export(&b, "f", 0, wb_func(&b, unary, "", f_code, sizeof f_code));
    u8 start_code[] = {0x41, 0x01, 0x10, (u8)ask, 0x1A, 0x0B};
    u32 start = wb_func(&b, none, "", start_code, sizeof start_code);
    b.start = start;
    b.has_start = with_start;
    wb_export(&b, "ask", 0, ask);
    *bytes = wb_finish(&b);
    char error[200];
    WasmModule *m = wasm_parse(bytes->items, bytes->len, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    return m;
}

TEST(wasm_suspend_and_resume) {
    ByteBuf bytes;
    WasmModule *m = asking_module(&bytes, false);
    u32 asked = 0;
    WasmImport imports[] = {{"env", "ask", "i:i", host_ask}};
    char error[200];
    WasmInstance *in = wasm_instantiate(m, imports, 1, &asked, NULL, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    u64 a = 5, r = 0;
    CHECK(!wasm_suspended(in));
    CHECK_EQ(wasm_resume(in, 1, &r), WASM_TRAP_CALL); // nothing to resume

    // Parked two calls deep, then again in the outer function.
    CHECK_EQ(wasm_call(in, S("f"), &a, 1, &r, 1), WASM_SUSPENDED);
    CHECK(wasm_suspended(in));
    CHECK_EQ(asked, 1);
    CHECK_EQ(wasm_call(in, S("f"), &a, 1, &r, 1), WASM_TRAP_CALL); // it is busy
    CHECK_EQ(wasm_resume(in, 20, &r), WASM_SUSPENDED);
    CHECK_EQ(asked, 2);
    CHECK_EQ(wasm_resume(in, 3, &r), WASM_OK);
    CHECK_EQ(r, 43); // 20 * 2 + 3
    CHECK(!wasm_suspended(in));
    CHECK_EQ(wasm_resume(in, 1, &r), WASM_TRAP_CALL);

    // The value resumed with is narrowed to the type the import returns.
    CHECK_EQ(wasm_call(in, S("f"), &a, 1, &r, 1), WASM_SUSPENDED);
    CHECK_EQ(wasm_resume(in, 0xFFFFFFFF00000001ull, &r), WASM_SUSPENDED);
    CHECK_EQ(wasm_resume(in, 0, &r), WASM_OK);
    CHECK_EQ(r, 2);

    // An import called from outside suspends and resumes too.
    a = 7;
    CHECK_EQ(wasm_call(in, S("ask"), &a, 1, &r, 1), WASM_SUSPENDED);
    CHECK_EQ(wasm_resume(in, 9, &r), WASM_OK);
    CHECK_EQ(r, 9);

    // Fuel belongs to the stretch: none left, and the resumed run stops.
    a = 5;
    CHECK_EQ(wasm_call(in, S("f"), &a, 1, &r, 1), WASM_SUSPENDED);
    wasm_set_fuel(in, 0);
    CHECK_EQ(wasm_resume(in, 1, &r), WASM_TRAP_FUEL);
    CHECK(!wasm_suspended(in));
    wasm_set_fuel(in, 1000);
    CHECK_EQ(wasm_call(in, S("f"), &a, 1, &r, 1), WASM_SUSPENDED);

    wasm_instance_free(in); // parked: freed as it is
    wasm_module_free(m);
    array_free(&bytes);

    // A start function cannot wait: there is no instance to resume yet.
    m = asking_module(&bytes, true);
    CHECK(wasm_instantiate(m, imports, 1, &asked, NULL, error, sizeof error) == NULL);
    CHECK(strstr(error, "suspended") != NULL);
    wasm_module_free(m);
    array_free(&bytes);
}

// True when the module is refused, with a reason.
static bool rejected(ByteBuf bytes) {
    char error[200] = "";
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    bool refused = m == NULL && error[0];
    wasm_module_free(m);
    array_free(&bytes);
    return refused;
}

static bool bad_body(const char *params, const char *results, const char *locals, const u8 *code,
                     usize len) {
    return rejected(one_function(params, results, locals, code, len));
}

TEST(wasm_validation) {
    // The file itself.
    ByteBuf empty = {0};
    CHECK(rejected(empty));
    ByteBuf junk = {0};
    wb_bytes(&junk, "\0asm\2\0\0\0", 8);
    CHECK(rejected(junk));
    ByteBuf good = one_function("", "", "", CODE(0x0B));
    u32 accepted = 0;
    for (usize cut = 0; cut < good.len; cut++) {
        ByteBuf part = {0};
        wb_bytes(&part, good.items, cut);
        accepted += !rejected(part);
    }
    // Cut after the header or after the types it is a smaller module; anywhere
    // else something is missing.
    CHECK_EQ(accepted, 2);
    array_free(&good);

    // Types.
    CHECK(bad_body("if", "i", "", CODE(0x20, 0x00, 0x20, 0x01, 0x6A, 0x0B))); // i32.add of a float
    CHECK(bad_body("", "i", "", CODE(0x6A, 0x0B)));                           // nothing to add
    CHECK(bad_body("", "i", "", CODE(0x0B)));                                 // no result
    CHECK(bad_body("", "", "", CODE(0x41, 0x01, 0x0B)));                      // a value left over
    CHECK(bad_body("", "i", "", CODE(0x42, 0x01, 0x0B)));                     // the wrong result
    CHECK(bad_body("", "", "", CODE(0x20, 0x00, 0x1A, 0x0B)));                // no such local
    CHECK(bad_body("i", "", "", CODE(0x43, 0, 0, 0, 0, 0x21, 0x00, 0x0B)));   // f32 into an i32
    CHECK(bad_body("", "", "", CODE(0x0C, 0x01, 0x0B)));                      // branch too far
    CHECK(bad_body("", "", "", CODE(0x02, 0x40, 0x0B)));                      // block not closed
    CHECK(bad_body("", "", "", CODE(0x0B, 0x0B)));                            // one end too many
    CHECK(bad_body("", "", "", CODE(0x05, 0x0B)));                            // else without if
    CHECK(bad_body("", "i", "",
                   CODE(0x41, 0x01, 0x04, 0x7F, 0x41, 0x02, 0x0B, 0x0B)));  // if, value, no else
    CHECK(bad_body("", "", "", CODE(0x10, 0x09, 0x0B)));                    // no such function
    CHECK(bad_body("", "", "", CODE(0x23, 0x00, 0x1A, 0x0B)));              // no such global
    CHECK(bad_body("", "", "", CODE(0x41, 0x00, 0x11, 0x00, 0x00, 0x0B)));  // no table
    CHECK(bad_body("", "i", "", CODE(0x41, 0x00, 0x28, 0x03, 0x00, 0x0B))); // alignment too large
    CHECK(bad_body("", "", "", CODE(0xD2, 0x00, 0x1A, 0x0B)));              // references
    CHECK(bad_body("", "", "", CODE(0xFD, 0x00, 0x0B)));                    // SIMD
    CHECK(bad_body("", "", "", CODE(0xFC, 0x0C, 0x00, 0x00, 0x0B)));        // table.init
    CHECK(bad_body("", "", "", CODE(0xFC, 0x09, 0x00, 0x0B)));              // no such data
    CHECK(bad_body("", "", "",
                   CODE(0x41, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00, 0x1A, 0x0B))); // long number
    CHECK(bad_body("", "", "", CODE(0x02, 0x05, 0x0B, 0x0B))); // no such block type
    CHECK(bad_body(
        "i", "i", "",
        CODE(0x02, 0x7F, 0x20, 0x00, 0x0E, 0x01, 0x00, 0x01, 0x0B, 0x0B))); // targets disagree
    CHECK(bad_body(
        "", "i", "",
        CODE(0x41, 0x01, 0x43, 0, 0, 0, 0, 0x41, 0x01, 0x1B, 0x0B))); // select of two types
    // Dead code may leave the stack as it likes, but not misuse known types.
    CHECK(!bad_body("", "i", "", CODE(0x00, 0x6A, 0x0B)));
    CHECK(bad_body("", "i", "", CODE(0x00, 0x43, 0, 0, 0, 0, 0x45, 0x0B))); // i32.eqz of an f32

    // Memory instructions without a memory, a constant global assigned.
    WasmBuild b = {0};
    wb_export(&b, "f", 0, wb_func(&b, wb_type(&b, "", "i"), "", CODE(0x3F, 0x00, 0x0B)));
    CHECK(rejected(wb_finish(&b)));
    b = (WasmBuild){0};
    wb_global(&b, 'i', false, 1);
    wb_func(&b, wb_type(&b, "", ""), "", CODE(0x41, 0x00, 0x24, 0x00, 0x0B));
    CHECK(rejected(wb_finish(&b)));
    // Two exports with one name; an export of nothing; a start function with arguments.
    b = (WasmBuild){0};
    u32 f = wb_func(&b, wb_type(&b, "i", ""), "", CODE(0x0B));
    wb_export(&b, "x", 0, f);
    wb_export(&b, "x", 0, f);
    CHECK(rejected(wb_finish(&b)));
    b = (WasmBuild){0};
    wb_export(&b, "x", 2, 0);
    CHECK(rejected(wb_finish(&b)));
    b = (WasmBuild){0};
    b.start = wb_func(&b, wb_type(&b, "i", ""), "", CODE(0x0B));
    b.has_start = true;
    CHECK(rejected(wb_finish(&b)));
    // Elements beyond the functions; a memory of more than 4 GiB; limits upside down.
    b = (WasmBuild){0};
    wb_table(&b, 1);
    u32 nine = 9;
    wb_elem(&b, 0, &nine, 1);
    CHECK(rejected(wb_finish(&b)));
    b = (WasmBuild){0};
    wb_memory(&b, 65537, 0);
    CHECK(rejected(wb_finish(&b)));
    b = (WasmBuild){0};
    wb_memory(&b, 3, 2);
    CHECK(rejected(wb_finish(&b)));
    // An imported memory: only functions can be imported.
    b = (WasmBuild){0};
    wb_name(&b.imports, "env");
    wb_name(&b.imports, "memory");
    wb_bytes(&b.imports, (const u8[]){0x02, 0x00, 0x01}, 3);
    b.import_count = 1;
    CHECK(rejected(wb_finish(&b)));

    // Sections out of order, a section longer than the file, a count larger
    // than what is left.
    ByteBuf raw = {0};
    wb_bytes(&raw, "\0asm\1\0\0\0", 8);
    wb_bytes(&raw, (const u8[]){0x03, 0x01, 0x00, 0x01, 0x01, 0x00}, 6);
    CHECK(rejected(raw));
    raw = (ByteBuf){0};
    wb_bytes(&raw, "\0asm\1\0\0\0", 8);
    wb_bytes(&raw, (const u8[]){0x01, 0x7F, 0x00}, 3);
    CHECK(rejected(raw));
    raw = (ByteBuf){0};
    wb_bytes(&raw, "\0asm\1\0\0\0", 8);
    wb_bytes(&raw, (const u8[]){0x01, 0x05, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F}, 7);
    CHECK(rejected(raw));
    // A function declared with millions of locals.
    raw = (ByteBuf){0};
    wb_bytes(&raw, "\0asm\1\0\0\0", 8);
    wb_bytes(&raw, (const u8[]){0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02, 0x01, 0x00, 0x0A,
                                0x0A, 0x01, 0x08, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x7F, 0x0B},
             22);
    CHECK(rejected(raw));
    // What custom sections hold does not matter, their framing does.
    raw = (ByteBuf){0};
    wb_bytes(&raw, "\0asm\1\0\0\0", 8);
    wb_bytes(&raw, (const u8[]){0x00, 0x05, 0x04, 'n', 'a', 'm', 'e'}, 7);
    WasmModule *m = wasm_parse(raw.items, raw.len, NULL, 0);
    CHECK(m != NULL);
    wasm_module_free(m);
    array_free(&raw);
}

// --- manifests ----------------------------------------------------------------

static bool manifest_ok(const char *json) {
    char error[200] = "";
    Extension *ext = extension_parse(str_from_cstr(json), error, sizeof error);
    bool ok = ext != NULL;
    if (!ok && !error[0]) test_fail(__FILE__, __LINE__, "refused without a reason: %s", json);
    extension_free(ext);
    return ok;
}

TEST(extension_manifest) {
    char error[200];
    Extension *ext = extension_parse(
        S("// comments are fine\n"
          "{ \"id\": \"my-ext\", \"name\": \"Mine\", \"version\": \"0.1\", \"module\": "
          "\"m.wasm\",\n"
          "  \"languages\": [ { \"name\": \"quill\", \"extensions\": [\"ql\", \"quill\"],\n"
          "      \"filenames\": [\"Quillfile\"], \"grammar\": \"grammar/quill\",\n"
          "      \"queries\": \"queries\", \"indent_width\": 2, \"use_tabs\": true,\n"
          "      \"lsp\": { \"command\": [\"quill-ls\", \"--stdio\"] } } ],\n"
          "  \"themes\": [ { \"name\": \"Dusk 2\", \"path\": \"themes/dusk.json\" } ],\n"
          "  \"commands\": [ { \"id\": \"sort-lines\", \"title\": \"Sort Lines\", \"menu\": "
          "\"Edit\",\n"
          "      \"keys\": \"ctrl-alt-s\" }, { \"id\": \"b\", \"title\": \"B\", \"function\": "
          "\"run_b\" } ], }"),
        error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (!ext) return;
    CHECK_STR(ext->id, S("my-ext"));
    CHECK_STR(ext->name, S("Mine"));
    CHECK(ext->native);
    CHECK_EQ(ext->language_count, 1);
    CHECK_STR(ext->languages[0].name, S("quill"));
    CHECK_EQ(ext->languages[0].extension_count, 2);
    CHECK_STR(ext->languages[0].extensions[1], S("quill"));
    CHECK_STR(ext->languages[0].filenames[0], S("Quillfile"));
    CHECK_EQ(ext->languages[0].settings.indent_width, 2);
    CHECK_EQ(ext->languages[0].settings.use_tabs, 1);
    CHECK_EQ(ext->languages[0].settings.tab_width, 0);
    CHECK_STR(json_str(json_at(json_get(ext->languages[0].lsp, "command"), 0), S("")),
              S("quill-ls"));
    CHECK_EQ(ext->theme_count, 1);
    CHECK_STR(ext->themes[0].name, S("Dusk 2"));
    CHECK_EQ(ext->command_count, 2);
    CHECK_STR(ext->commands[0].function, S("sort_lines")); // from the id
    CHECK_STR(ext->commands[0].menu, S("Edit"));
    CHECK_STR(ext->commands[0].keys, S("ctrl-alt-s"));
    CHECK_STR(ext->commands[1].function, S("run_b"));
    extension_free(ext);

    CHECK(manifest_ok("{\"id\": \"a\"}"));
    CHECK(!manifest_ok(""));
    CHECK(!manifest_ok("[]"));
    CHECK(!manifest_ok("{\"name\": \"no id\"}"));
    CHECK(!manifest_ok("{\"id\": 7}"));
    // Ids become folder names and parts of action names.
    CHECK(!manifest_ok("{\"id\": \"\"}"));
    CHECK(!manifest_ok("{\"id\": \"../up\"}"));
    CHECK(!manifest_ok("{\"id\": \"a/b\"}"));
    CHECK(!manifest_ok("{\"id\": \"Upper\"}"));
    CHECK(!manifest_ok("{\"id\": \".hidden\"}"));
    CHECK(!manifest_ok("{\"id\": \"-dash\"}"));
    CHECK(!manifest_ok("{\"id\": \"a b\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\\u0000b\"}"));
    CHECK(!manifest_ok("{\"id\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"name\": \"two\\nlines\"}"));
    // Paths stay inside the folder.
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"../m.wasm\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"/tmp/m.wasm\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"x/../../m.wasm\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"x//m.wasm\"}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"x\\\\m.wasm\"}"));
    CHECK(manifest_ok("{\"id\": \"a\", \"module\": \"x/..m.wasm\"}")); // a name, not a way up
    CHECK(
        !manifest_ok("{\"id\": \"a\", \"themes\": [{\"name\": \"t\", \"path\": \"../t.json\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"themes\": [{\"name\": \"a/b\", \"path\": \"t.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"themes\": [{\"name\": \"wye-dark\", \"path\": \"t.json\"}]}"));
    // Every built-in theme's name is taken, not only Wye's own two.
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"themes\": [{\"name\": \"catppuccin-mocha\", \"path\": \"t.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"themes\": [{\"name\": \"everforest-light\", \"path\": \"t.json\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"themes\": [{\"name\": \"t\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"themes\": {}}"));
    CHECK(manifest_ok(
        "{\"id\": \"a\", \"icon_themes\": [{\"name\": \"Mine 1.0\", \"path\": \"i/m.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"icon_themes\": [{\"name\": \"wye\", \"path\": \"m.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"icon_themes\": [{\"name\": \"a/b\", \"path\": \"m.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"icon_themes\": [{\"name\": \"m\", \"path\": \"../m.json\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"grammar\": \"../../lib/evil\"}]}"));
    CHECK(
        !manifest_ok("{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"queries\": \"/etc\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"languages\": [{\"name\": \"Q!\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"languages\": [{\"name\": \"q\"}, {\"name\": \"q\"}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"extensions\": [\"a/b\"]}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"symbol\": \"x;y\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"lsp\": {}}]}"));
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"lsp\": {\"command\": \"sh\"}}]}"));
    CHECK(manifest_ok(
        "{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"extensions\": [\"q\"]}]}"));
    // Commands.
    CHECK(!manifest_ok(
        "{\"id\": \"a\", \"commands\": [{\"id\": \"c\", \"title\": \"C\"}]}")); // no module
    CHECK(manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c\", "
                      "\"title\": \"C\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c d\", "
                       "\"title\": \"C\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c\", "
                       "\"title\": \"C\"}, {\"id\": \"c\", \"title\": \"D\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c\", "
                       "\"title\": \"C\", \"menu\": \"File > Evil\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"commands\": [{\"id\": \"c\", "
                       "\"title\": \"C\", \"function\": \"not a name\"}]}"));
    // The action "ext:<id>.<command>" has to fit where actions are kept.
    CHECK(
        !manifest_ok("{\"id\": \"aaaaaaaaaaaaaaaaaaaaaaaa\", \"module\": \"m.wasm\", \"commands\": "
                     "[{\"id\": \"cccccccccccccccccccccccccccccc\", \"title\": \"C\"}]}"));

    CHECK(extension_path_ok(S("a/b.c")));
    CHECK(!extension_path_ok(S("")));
    CHECK(!extension_path_ok(S("a/./b")));
    CHECK(!extension_path_ok(S("a/")));
    CHECK(extension_id_ok(S("abc-1")));
    CHECK(!extension_id_ok(S("abc_1")));
}

// --- extensions on disk ----------------------------------------------------------

static void write_at(const char *dir, const char *relative, Str data) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, relative);
    for (char *p = path + strlen(dir) + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(path);
        *p = '/';
    }
    CHECK(os_write_file(path, data));
}

// Removes a folder made by these tests.
static void remove_all(const char *path) {
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[1024];
        struct stat st;
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            remove_all(child);
        else
            unlink(child);
    }
    if (d) closedir(d);
    rmdir(path);
}

static void temp_dir(char *out, usize cap) {
    snprintf(out, cap, "/tmp/wye-test-ext-XXXXXX");
    CHECK(mkdtemp(out) != NULL);
}

// The editor, as far as a command can tell.
typedef struct Fake {
    Str text;
    ExtRange selections[4];
    u32 selection_count;
    bool no_document;
    char *result; // the text after the command's edits
    u32 applied, edit_count;
    char message[400], log[400];
} Fake;

static bool fake_document(void *user, Arena *arena, ExtDocument *out) {
    UNUSED(arena);
    Fake *f = user;
    if (f->no_document) return false;
    out->text = f->text;
    out->path = S("/project/notes.txt");
    out->language = S("markdown");
    out->selections = f->selections;
    out->selection_count = f->selection_count;
    return true;
}

static bool fake_apply(void *user, const Replacement *edits, u32 count) {
    Fake *f = user;
    ByteBuf out = {0};
    u32 at = 0;
    for (u32 i = 0; i < count; i++) {
        // Sorted, apart, inside the text.
        if (edits[i].start < at || edits[i].end < edits[i].start || edits[i].end > f->text.len ||
            (i && edits[i].start == edits[i - 1].end))
            test_fail(__FILE__, __LINE__, "edit %u is out of order", i);
        wb_bytes(&out, f->text.ptr + at, edits[i].start - at);
        wb_bytes(&out, edits[i].text.ptr, edits[i].text.len);
        at = edits[i].end;
    }
    wb_bytes(&out, f->text.ptr + at, f->text.len - at);
    wb_byte(&out, 0);
    free(f->result);
    f->result = (char *)out.items;
    f->applied++;
    f->edit_count = count;
    return true;
}

static void fake_message(void *user, Str text) {
    Fake *f = user;
    snprintf(f->message, sizeof f->message, "%.*s", STR_ARG(text));
}

static void fake_log(void *user, Str text) {
    Fake *f = user;
    snprintf(f->log, sizeof f->log, "%.*s", STR_ARG(text));
}

static ExtHost fake_host(Fake *f) {
    return (ExtHost){f, fake_document, fake_apply, fake_message, fake_log};
}

TEST(extension_example_commands) {
    char error[300];
    Extension *ext = extension_load(WYE_SOURCE_DIR "/extensions/example", error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (!ext) return;
    CHECK(!ext->native);
    CHECK_EQ(ext->command_count, 3);
    CHECK_EQ(ext->theme_count, 1);
    CHECK_EQ(ext->language_count, 1);

    // Uppercase: two selections, one step.
    Fake f = {
        .text = S("one two three\nfour\n"), .selections = {{4, 7}, {14, 18}}, .selection_count = 2};
    ExtHost host = fake_host(&f);
    CHECK(extension_run(ext, S("uppercase"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK_EQ(f.applied, 1);
    CHECK_EQ(f.edit_count, 2);
    CHECK_STR(str_from_cstr(f.result), S("one TWO three\nFOUR\n"));
    // With only a cursor: everything.
    f.selections[0] = (ExtRange){3, 3};
    f.selection_count = 1;
    CHECK(extension_run(ext, S("uppercase"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.result), S("ONE TWO THREE\nFOUR\n"));
    CHECK_EQ(f.applied, 2);

    // Sort Lines: all of them; the last line break stays last.
    f.text = S("pear\napple\nfig\napple pie\n");
    CHECK(extension_run(ext, S("sort-lines"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.result), S("apple\napple pie\nfig\npear\n"));
    // Only the lines the selection touches.
    f.text = S("d\nc\nb\na\n");
    f.selections[0] = (ExtRange){2, 5}; // from "c" into "b"
    CHECK(extension_run(ext, S("sort-lines"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.result), S("d\nb\nc\na\n"));
    // A few thousand lines fit the default budget.
    ByteBuf big = {0};
    for (u32 i = 0; i < 5000; i++) {
        char line[32];
        int n = snprintf(line, sizeof line, "%05u\n", (i * 7919u) % 5000u);
        wb_bytes(&big, line, (usize)n);
    }
    f.text = (Str){(const char *)big.items, big.len};
    f.selections[0] = (ExtRange){0, 0};
    CHECK(extension_run(ext, S("sort-lines"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(!strncmp(f.result, "00000\n00001\n00002\n", 18));
    CHECK(!strcmp(f.result + big.len - 12, "04998\n04999\n"));
    array_free(&big);

    // Count Words: a message, no edit.
    u32 before = f.applied;
    f.text = S("one two  three\nfour");
    CHECK(extension_run(ext, S("count"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.message), S("4 words, 2 lines"));
    CHECK_EQ(f.applied, before);

    // No document: commands do nothing, quietly.
    f.no_document = true;
    f.message[0] = 0;
    CHECK(extension_run(ext, S("sort-lines"), &host, NULL, error, sizeof error));
    CHECK(extension_run(ext, S("count"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.message), S("0 words, 0 lines"));
    CHECK_EQ(f.applied, before);
    // Text that is not UTF-8 is not shown to extensions.
    f.no_document = false;
    f.text = S("caf\xE9 au lait");
    CHECK(extension_run(ext, S("count"), &host, NULL, error, sizeof error));
    CHECK_STR(str_from_cstr(f.message), S("0 words, 0 lines"));

    CHECK(!extension_run(ext, S("nothing"), &host, NULL, error, sizeof error));
    // Too little fuel: stopped, and nothing changed.
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 200;
    f.text = S("b\na\n");
    CHECK(!extension_run(ext, S("sort-lines"), &host, &limits, error, sizeof error));
    CHECK(strstr(error, "too long") != NULL);
    CHECK_EQ(f.applied, before);
    free(f.result);
    extension_free(ext);
}

typedef struct Rep {
    u32 start, end, ptr, len;
    bool taken; // what wye.replace is expected to answer
} Rep;

// A module with a command "cmd" that makes these calls to wye.replace and
// stops at "unreachable" when one is not answered as expected; "spin" loops;
// "talk" sends bytes [ptr, ptr + len) as a message. `data` sits at address 16.
static ByteBuf api_module(const Rep *reps, u32 count, Str data, u32 talk_ptr, u32 talk_len) {
    WasmBuild b = {0};
    u32 none = wb_type(&b, "", "");
    u32 replace = wb_import(&b, "wye", "replace", wb_type(&b, "iiii", "i"));
    u32 message = wb_import(&b, "wye", "message", wb_type(&b, "ii", ""));
    wb_memory(&b, 1, 1);
    wb_data(&b, 16, data.ptr, (u32)data.len);
    ByteBuf code = {0};
    for (u32 i = 0; i < count; i++) {
        const u32 args[4] = {reps[i].start, reps[i].end, reps[i].ptr, reps[i].len};
        for (int k = 0; k < 4; k++) {
            wb_byte(&code, 0x41);
            wb_s64(&code, (i32)args[k]);
        }
        wb_byte(&code, 0x10);
        wb_u32(&code, replace);
        if (reps[i].taken) wb_byte(&code, 0x45);
        wb_bytes(&code, (const u8[]){0x04, 0x40, 0x00, 0x0B}, 4);
    }
    wb_byte(&code, 0x0B);
    wb_export(&b, "cmd", 0, wb_func(&b, none, "", code.items, code.len));
    wb_export(&b, "spin", 0, wb_func(&b, none, "", CODE(0x03, 0x40, 0x0C, 0x00, 0x0B, 0x0B)));
    array_clear(&code);
    wb_byte(&code, 0x41);
    wb_s64(&code, (i32)talk_ptr);
    wb_byte(&code, 0x41);
    wb_s64(&code, (i32)talk_len);
    wb_byte(&code, 0x10);
    wb_u32(&code, message);
    wb_byte(&code, 0x0B);
    wb_export(&b, "talk", 0, wb_func(&b, none, "", code.items, code.len));
    array_free(&code);
    return wb_finish(&b);
}

static const char k_api_manifest[] =
    "{ \"id\": \"api\", \"module\": \"m.wasm\", \"commands\": ["
    "{\"id\": \"cmd\", \"title\": \"Cmd\"}, {\"id\": \"spin\", \"title\": \"Spin\"},"
    "{\"id\": \"talk\", \"title\": \"Talk\"} ] }";

// Runs `command` of a module made by api_module against `f`.
static bool api_run(const Rep *reps, u32 count, Str data, u32 talk_ptr, u32 talk_len,
                    const char *command, Fake *f, char *error, usize error_cap) {
    char dir[64];
    temp_dir(dir, sizeof dir);
    ByteBuf bytes = api_module(reps, count, data, talk_ptr, talk_len);
    write_at(dir, "extension.json", str_from_cstr(k_api_manifest));
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    Extension *ext = extension_load(dir, error, error_cap);
    if (!ext) test_fail(__FILE__, __LINE__, "not loaded: %s", error);
    ExtHost host = fake_host(f);
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 2000000;
    bool ok = ext && extension_run(ext, str_from_cstr(command), &host, &limits, error, error_cap);
    extension_free(ext);
    remove_all(dir);
    return ok;
}

TEST(extension_command_api) {
    char error[300];
    // "héllo wörld", 13 bytes: é is bytes 1-2, ö bytes 8-9.
    Fake f = {.text = S("h\xC3\xA9llo w\xC3\xB6rld"), .selection_count = 1};
    Str data = S("ABC\xFFxyz"); // at 16; byte 19 is not UTF-8

    // Edits given out of order, touching ones joined, an insertion.
    Rep some[] = {{7, 13, 16, 3, true}, // "wörld" -> "ABC"
                  {0, 1, 20, 1, true},  // "h" -> "x"
                  {1, 3, 21, 2, true},  // "é" -> "yz", touching the one before
                  {6, 6, 16, 1, true},  // insert "A" before the space
                  {4, 4, 16, 0, true}}; // nothing: accepted, not an edit
    CHECK(api_run(some, 5, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK_EQ(f.applied, 1);
    CHECK_EQ(f.edit_count, 3);
    CHECK_STR(str_from_cstr(f.result), S("xyzlloA ABC"));

    // Refused one by one: through a character, backwards, outside the text,
    // bytes that are not UTF-8.
    Rep refused[] = {{2, 3, 16, 1, false},  {0, 2, 16, 1, false}, {5, 4, 16, 1, false},
                     {0, 14, 16, 1, false}, {0, 1, 18, 2, false}, {13, 13, 16, 3, true}};
    CHECK(api_run(refused, 6, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK_EQ(f.applied, 2);
    CHECK_STR(str_from_cstr(f.result), S("h\xC3\xA9llo w\xC3\xB6rldABC"));

    // Overlapping edits: each is fine, together they are not. Nothing changes.
    Rep overlap[] = {{0, 4, 16, 1, true}, {3, 6, 16, 1, true}};
    CHECK(!api_run(overlap, 2, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK(strstr(error, "overlap") != NULL);
    Rep twice[] = {{0, 4, 16, 1, true}, {0, 4, 17, 1, true}};
    CHECK(!api_run(twice, 2, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK_EQ(f.applied, 2);
    // Two insertions at one place keep the order they were asked in.
    Rep inserts[] = {{4, 4, 16, 1, true}, {4, 4, 17, 1, true}};
    CHECK(api_run(inserts, 2, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK_STR(str_from_cstr(f.result), S("h\xC3\xA9lABlo w\xC3\xB6rld"));
    CHECK_EQ(f.applied, 3);

    // A pointer outside the memory stops the command; edits before it are lost.
    Rep wild[] = {{0, 1, 16, 1, true}, {0, 1, 65530, 100, true}};
    CHECK(!api_run(wild, 2, data, 16, 0, "cmd", &f, error, sizeof error));
    CHECK(strstr(error, "out of bounds") != NULL);
    CHECK_EQ(f.applied, 3);
    // A command that never returns.
    CHECK(!api_run(NULL, 0, data, 16, 0, "spin", &f, error, sizeof error));
    CHECK(strstr(error, "too long") != NULL);
    // No document: every edit is refused.
    f.no_document = true;
    Rep none[] = {{0, 0, 16, 1, false}};
    CHECK(api_run(none, 1, data, 16, 0, "cmd", &f, error, sizeof error));
    f.no_document = false;

    // Messages: one line, control characters become spaces, broken UTF-8 is cut.
    CHECK(api_run(NULL, 0, S("two\nlines\ttabbed"), 16, 16, "talk", &f, error, sizeof error));
    CHECK_STR(str_from_cstr(f.message), S("two lines tabbed"));
    f.message[0] = 0;
    CHECK(api_run(NULL, 0, S("ok\xFF\xFF"), 16, 4, "talk", &f, error, sizeof error));
    CHECK_STR(str_from_cstr(f.message), S("ok"));
    CHECK(!api_run(NULL, 0, S("x"), 65535, 2, "talk", &f, error, sizeof error));
    free(f.result);
}

TEST(extension_load_checks_files) {
    char dir[64], error[300];
    temp_dir(dir, sizeof dir);
    CHECK(extension_load(dir, error, sizeof error) == NULL); // no manifest
    CHECK(strstr(error, "extension.json") != NULL);
    CHECK(extension_load("/nonexistent/wye-ext", error, sizeof error) == NULL);

    // A module that is not WebAssembly, one that lacks the function, one
    // that wants an import Wye does not have.
    write_at(dir, "extension.json", str_from_cstr(k_api_manifest));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "m.wasm") != NULL);
    write_at(dir, "m.wasm", S("not wasm at all"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "WebAssembly") != NULL);
    WasmBuild b = {0};
    u32 none = wb_type(&b, "", "");
    wb_export(&b, "cmd", 0, wb_func(&b, none, "", CODE(0x0B)));
    wb_export(&b, "spin", 0, 0);
    ByteBuf bytes = wb_finish(&b);
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "talk") != NULL);
    b = (WasmBuild){0};
    none = wb_type(&b, "", "");
    wb_import(&b, "env", "system", none);
    u32 f = wb_func(&b, none, "", CODE(0x0B));
    wb_export(&b, "cmd", 0, f);
    wb_export(&b, "spin", 0, f);
    wb_export(&b, "talk", 0, f);
    bytes = wb_finish(&b);
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "env.system") != NULL);
    // A command that takes arguments is not a command.
    b = (WasmBuild){0};
    f = wb_func(&b, wb_type(&b, "i", ""), "", CODE(0x0B));
    wb_export(&b, "cmd", 0, f);
    wb_export(&b, "spin", 0, f);
    wb_export(&b, "talk", 0, f);
    bytes = wb_finish(&b);
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "take and return nothing") != NULL);

    // Themes are read and checked; a grammar must be there for this platform.
    write_at(dir, "extension.json",
             S("{\"id\": \"t\", \"themes\": [{\"name\": \"t\", \"path\": \"t.json\"}]}"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    write_at(dir, "t.json", S("{ \"colors\": { \"background\": \"not a color\" } }"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    write_at(dir, "t.json", S("{ \"colors\": { \"background\": \"#102030\" } }"));
    Extension *ext = extension_load(dir, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (ext) {
        Str file = extension_file(ext, S("t.json"), NULL);
        CHECK(str_ends_with(file, S("/t.json")));
        CHECK_EQ(extension_file(ext, S("../t.json"), NULL).len, 0);
        CHECK_EQ(extension_file(ext, S("missing.json"), NULL).len, 0);
    }
    extension_free(ext);
    // Icon themes too, with their drawings read from the folder of the file.
    write_at(dir, "extension.json",
             S("{\"id\": \"i\", \"icon_themes\": [{\"name\": \"i\", \"path\": \"i.json\"}]}"));
    write_at(dir, "i.json", S("{ \"file_icons\": { \"a\": { \"path\": \"a.svg\" } } }"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "a.svg") != NULL);
    write_at(dir, "a.svg", S("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>"));
    ext = extension_load(dir, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext && ext->icon_theme_count == 1);
    extension_free(ext);
    write_at(dir, "extension.json",
             S("{\"id\": \"g\", \"languages\": [{\"name\": \"q\", \"grammar\": \"lib/q\"}]}"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "lib/q") != NULL);

    // A link that leads out of the folder is not a file of the extension.
    char outside[64], link_path[160], target[160];
    temp_dir(outside, sizeof outside);
    write_at(outside, "t.json", S("{ \"colors\": {} }"));
    write_at(dir, "extension.json",
             S("{\"id\": \"t\", \"themes\": [{\"name\": \"t\", \"path\": \"link/t.json\"}]}"));
    snprintf(link_path, sizeof link_path, "%s/link", dir);
    CHECK_EQ(symlink(outside, link_path), 0);
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    unlink(link_path);
    snprintf(target, sizeof target, "%s/t.json", outside);
    snprintf(link_path, sizeof link_path, "%s/t2.json", dir);
    CHECK_EQ(symlink(target, link_path), 0);
    write_at(dir, "extension.json",
             S("{\"id\": \"t\", \"themes\": [{\"name\": \"t\", \"path\": \"t2.json\"}]}"));
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    remove_all(dir);
    remove_all(outside);
}

TEST(extension_install) {
    char home[64], error[300], id[64], path[256];
    temp_dir(home, sizeof home);
    char extensions[128];
    snprintf(extensions, sizeof extensions, "%s/config/extensions", home);
    bool native = true;

    // The example, from the repository: copied whole, loadable from its new place.
    CHECK(extension_install(WYE_SOURCE_DIR "/extensions/example", extensions, false, id, sizeof id,
                            &native, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK_STR(str_from_cstr(id), S("example"));
    CHECK(!native);
    snprintf(path, sizeof path, "%s/example", extensions);
    Extension *ext = extension_load(path, error, sizeof error);
    CHECK(ext != NULL);
    extension_free(ext);
    snprintf(path, sizeof path, "%s/example/themes/dusk.json", extensions);
    CHECK(os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/.installing-example", extensions);
    CHECK(!os_file_info(path).exists);
    // Twice: refused, the first copy stays.
    CHECK(!extension_install(WYE_SOURCE_DIR "/extensions/example", extensions, false, id, sizeof id,
                             &native, error, sizeof error));
    CHECK(strstr(error, "already") != NULL);

    // Hidden files stay behind; a link stops the installation and leaves nothing.
    char src[64];
    temp_dir(src, sizeof src);
    write_at(src, "extension.json", S("{\"id\": \"plain\"}"));
    write_at(src, ".git/config", S("secret"));
    write_at(src, "docs/readme.txt", S("hello"));
    CHECK(extension_install(src, extensions, false, id, sizeof id, &native, error, sizeof error));
    snprintf(path, sizeof path, "%s/plain/docs/readme.txt", extensions);
    CHECK(os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/plain/.git", extensions);
    CHECK(!os_file_info(path).exists);
    write_at(src, "extension.json", S("{\"id\": \"linked\"}"));
    snprintf(path, sizeof path, "%s/passwd", src);
    CHECK_EQ(symlink("/etc/passwd", path), 0);
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &native, error, sizeof error));
    CHECK(strstr(error, "link") != NULL);
    snprintf(path, sizeof path, "%s/linked", extensions);
    CHECK(!os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/.installing-linked", extensions);
    CHECK(!os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/passwd", src);
    unlink(path);

    // A bad id never becomes a folder.
    write_at(src, "extension.json", S("{\"id\": \"../../escaped\"}"));
    CHECK(!extension_install(src, extensions, true, id, sizeof id, &native, error, sizeof error));
    snprintf(path, sizeof path, "%s/escaped", home);
    CHECK(!os_file_info(path).exists);

    // A grammar is native code: installed only when the caller says so.
    write_at(src, "extension.json",
             S("{\"id\": \"native\", \"languages\": [{\"name\": \"q\", \"grammar\": \"q\"}]}"));
    write_at(src, "q" EXT_LIBRARY_SUFFIX, S("not really a library"));
    native = false;
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &native, error, sizeof error));
    CHECK(native);
    CHECK(strstr(error, "native code") != NULL);
    snprintf(path, sizeof path, "%s/native", extensions);
    CHECK(!os_file_info(path).exists);
    CHECK(extension_install(src, extensions, true, id, sizeof id, &native, error, sizeof error));
    CHECK(os_file_info(path).exists);

    // So is a language server: a program Wye would start.
    write_at(src, "extension.json",
             S("{\"id\": \"server\", \"languages\": [{\"name\": \"q\","
               " \"lsp\": {\"command\": [\"sh\", \"-c\", \"anything\"]}}]}"));
    native = false;
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &native, error, sizeof error));
    CHECK(native);
    snprintf(path, sizeof path, "%s/server", extensions);
    CHECK(!os_file_info(path).exists);
    remove_all(src);
    remove_all(home);
}

// A grammar from a shared library under a name Wye does not know: what an
// extension's language comes down to.
TEST(extension_language_registry) {
    Arena *a = arena_new(0);
    LanguageRegistry *reg = registry_new(true);
    u32 before = registry_count(reg);
    CHECK(registry_for_path(reg, S("notes.quill")) == NULL);
    Str exts[] = {S("quill")}, files[] = {S("Quillfile")};
    LanguageSpec spec = {.name = S("quill"),
                         .library = WYE_TEST_GRAMMAR_DIR "/json/json.so",
                         .queries_dir = WYE_TEST_GRAMMAR_DIR "/json/queries",
                         .symbol = S("tree_sitter_json"),
                         .extensions = exts,
                         .extension_count = 1,
                         .filenames = files,
                         .filename_count = 1};
    spec.settings.use_tabs = -1;
    spec.settings.indent_width = 3;
    Str error;
    const Language *lang = registry_add(reg, &spec, a, &error);
    CHECK_STR(error, S(""));
    CHECK(lang != NULL);
    CHECK(registry_for_path(reg, S("notes.quill")) == lang);
    CHECK(registry_for_path(reg, S("dir/Quillfile")) == lang);
    CHECK(registry_find(reg, S("quill")) == lang);
    CHECK(language_has_grammar(lang));
    CHECK_EQ(language_settings(lang).indent_width, 3);
    CHECK_EQ(registry_count(reg), before + 1);

    Buffer *buf = buf_new(1, S("{\"key\": [1, true]}"));
    Syntax *syn = syntax_new(buf, reg, lang, NULL);
    u8 styles[18];
    syntax_highlight(syn, 0, 18, styles);
    CHECK_EQ(styles[9], SYN_number);
    CHECK_EQ(styles[12], SYN_constant);

    // Retired: no longer found, but the tree made with it still answers.
    registry_retire(reg, lang);
    CHECK(registry_for_path(reg, S("notes.quill")) == NULL);
    CHECK(registry_find(reg, S("quill")) == NULL);
    CHECK_EQ(registry_count(reg), before);
    syntax_highlight(syn, 0, 18, styles);
    CHECK_EQ(styles[9], SYN_number);
    syntax_free(syn);
    buf_free(buf);

    // The wrong entry point, a file that is not there, no grammar at all.
    spec.symbol = S("tree_sitter_nothing");
    CHECK(registry_add(reg, &spec, a, &error) == NULL);
    CHECK(error.len > 0);
    spec.library = "/nonexistent/grammar.so";
    CHECK(registry_add(reg, &spec, a, &error) == NULL);
    spec.library = NULL;
    spec.queries_dir = NULL;
    lang = registry_add(reg, &spec, a, &error);
    CHECK(lang != NULL && !language_has_grammar(lang));
    CHECK(registry_for_path(reg, S("x.quill")) == lang);
    // Built-in languages cannot be retired.
    const Language *c = registry_find(reg, S("c"));
    registry_retire(reg, c);
    CHECK(registry_find(reg, S("c")) == c);
    registry_free(reg);
    arena_free(a);
}

// The extension `make smoke-ext` installs, as far as it goes without the app:
// its manifest, its files, and its grammar under the name the manifest gives.
TEST(extension_brings_a_language) {
    char error[300];
    Extension *ext = extension_load(WYE_TEST_EXTENSION_DIR, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (!ext) return;
    CHECK(ext->native);
    CHECK_EQ(ext->language_count, 1);
    const ExtLanguage *l = &ext->languages[0];
    Str library = extension_file(ext, l->grammar, EXT_LIBRARY_SUFFIX);
    Str queries = extension_file(ext, l->queries, NULL);
    CHECK(library.len > 0 && queries.len > 0);
    LanguageRegistry *reg = registry_new(true);
    LanguageSpec spec = {.name = l->name,
                         .library = library.ptr,
                         .queries_dir = queries.ptr,
                         .extensions = l->extensions,
                         .extension_count = l->extension_count,
                         .settings = l->settings};
    Arena *a = arena_new(0);
    Str why;
    const Language *lang = registry_add(reg, &spec, a, &why);
    CHECK_STR(why, S(""));
    CHECK(lang != NULL && registry_for_path(reg, S("notes.quill")) == lang);
    if (lang) {
        Buffer *buf = buf_new(1, S("[null]"));
        Syntax *syn = syntax_new(buf, reg, lang, NULL);
        u8 styles[6];
        syntax_highlight(syn, 0, 6, styles);
        CHECK_EQ(styles[1], SYN_constant);
        syntax_free(syn);
        buf_free(buf);
    }
    registry_free(reg);
    arena_free(a);
    extension_free(ext);
}

static void raw_leb(ByteBuf *b, u32 v) {
    do {
        u8 byte = v & 0x7F;
        v >>= 7;
        array_push(b, (u8)(byte | (v ? 0x80 : 0)));
    } while (v);
}

// A module with one section: `count` globals, each an i32 constant.
static ByteBuf module_of_globals(u32 count) {
    ByteBuf body = {0}, out = {0};
    raw_leb(&body, count);
    for (u32 i = 0; i < count; i++) array_append(&body, (const u8 *)"\x7F\x00\x41\x00\x0B", 5);
    array_append(&out, (const u8 *)"\0asm\1\0\0\0", 8);
    array_push(&out, 6);
    raw_leb(&out, (u32)body.len);
    array_append(&out, body.items, body.len);
    array_free(&body);
    return out;
}

// What a module declares is paid for in memory before any of it runs: more than a real
// module has is refused, however many bytes the file can afford.
TEST(wasm_counts_have_a_ceiling) {
    CHECK(!rejected(module_of_globals(1000)));
    CHECK(rejected(module_of_globals(70000)));
}

// --- search providers ----------------------------------------------------------

#define PROVIDER(more)                                                                             \
    "{\"id\": \"a\", \"module\": \"m.wasm\", \"search_providers\": [{\"id\": \"find\", "           \
    "\"title\": \"Find\", \"host\": \"api.example.com\", \"request\": \"req\", "                   \
    "\"results\": \"res\"" more "}]}"

TEST(extension_search_provider_manifest) {
    char error[200];
    Extension *ext = extension_parse(
        S(PROVIDER(", \"key_header\": \"X-Key\", \"key_env\": \"FIND_KEY\"")), error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (!ext) return;
    CHECK_EQ(ext->search_provider_count, 1);
    CHECK_STR(ext->search_providers[0].id, S("find"));
    CHECK_STR(ext->search_providers[0].title, S("Find"));
    CHECK_STR(ext->search_providers[0].host, S("api.example.com"));
    CHECK_STR(ext->search_providers[0].key_header, S("X-Key"));
    CHECK_STR(ext->search_providers[0].key_env, S("FIND_KEY"));
    CHECK_STR(ext->search_providers[0].request, S("req"));
    CHECK_STR(ext->search_providers[0].results, S("res"));
    extension_free(ext);

    // A service that needs no key names neither the header nor the variable.
    CHECK(manifest_ok(PROVIDER("")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X-Key\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_env\": \"FIND_KEY\"")));
    // The key is never sent as a header the request is made of, nor as two lines.
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"Host\", \"key_env\": \"K\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"content-length\", \"key_env\": \"K\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X-Key: v\", \"key_env\": \"K\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X\\r\\nY\", \"key_env\": \"K\"")));
    CHECK(manifest_ok(PROVIDER(", \"key_header\": \"Hostess\", \"key_env\": \"K\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X-Key\", \"key_env\": \"find key\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X-Key\", \"key_env\": \"1KEY\"")));
    CHECK(!manifest_ok(PROVIDER(", \"key_header\": \"X-Key\", \"key_env\": \"A=B\"")));
}

static bool provider_ok(const char *field, const char *value) {
    char json[600];
    const char *id = "find", *title = "Find", *host = "api.example.com", *request = "req",
               *results = "res";
    if (!strcmp(field, "id")) id = value;
    if (!strcmp(field, "title")) title = value;
    if (!strcmp(field, "host")) host = value;
    if (!strcmp(field, "request")) request = value;
    if (!strcmp(field, "results")) results = value;
    snprintf(json, sizeof json,
             "{\"id\": \"a\", \"module\": \"m.wasm\", \"search_providers\": [{\"id\": \"%s\", "
             "\"title\": \"%s\", \"host\": \"%s\", \"request\": \"%s\", \"results\": \"%s\"}]}",
             id, title, host, request, results);
    return manifest_ok(json);
}

TEST(extension_search_provider_fields_are_checked) {
    CHECK(provider_ok("id", "brave-2"));
    // The two names ai.web.search has without an extension are not a provider's.
    CHECK(!provider_ok("id", "none"));
    CHECK(!provider_ok("id", "searxng"));
    CHECK(!provider_ok("id", "Brave"));
    CHECK(!provider_ok("id", ""));
    CHECK(!provider_ok("id", "a-name-longer-than-twenty-four"));
    CHECK(!provider_ok("title", ""));
    CHECK(!provider_ok("title", "two\\nlines"));

    // One host, by name, with a port or not: never an address with a path, a user or a scheme.
    CHECK(provider_ok("host", "api.example.com:8443"));
    CHECK(provider_ok("host", "a-b.example.com"));
    CHECK(provider_ok("host", "127.0.0.1:1"));
    CHECK(provider_ok("host", "a.example.com:65535"));
    CHECK(!provider_ok("host", ""));
    CHECK(!provider_ok("host", "localhost"));
    CHECK(!provider_ok("host", "https://api.example.com"));
    CHECK(!provider_ok("host", "api.example.com/path"));
    CHECK(!provider_ok("host", "user@api.example.com"));
    CHECK(!provider_ok("host", "API.example.com"));
    CHECK(!provider_ok("host", ".example.com"));
    CHECK(!provider_ok("host", "example.com."));
    CHECK(!provider_ok("host", "a..example.com"));
    CHECK(!provider_ok("host", "-a.example.com"));
    CHECK(!provider_ok("host", "a-.example.com"));
    CHECK(!provider_ok("host", "a.-example.com"));
    CHECK(!provider_ok("host", "a.example.com:"));
    CHECK(!provider_ok("host", "a.example.com:0"));
    CHECK(!provider_ok("host", "a.example.com:65536"));
    CHECK(!provider_ok("host", "a.example.com:123456"));
    CHECK(!provider_ok("host", "a.example.com:8a"));
    CHECK(!provider_ok("host", "a.example.com:80:81"));

    CHECK(provider_ok("request", "Brave_request2"));
    CHECK(!provider_ok("request", ""));
    CHECK(!provider_ok("request", "a-b"));
    CHECK(!provider_ok("results", "a b"));
    CHECK(!provider_ok("results",
                       "a_name_that_is_longer_than_the_sixty_four_bytes_a_function_may_have"));

    // Twice, without a module, more than eight, and not a list.
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"search_providers\": ["
                       "{\"id\": \"x\", \"title\": \"X\", \"host\": \"a.b\", \"request\": \"q\", "
                       "\"results\": \"r\"},"
                       "{\"id\": \"x\", \"title\": \"Y\", \"host\": \"a.b\", \"request\": \"q\", "
                       "\"results\": \"r\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"search_providers\": [{\"id\": \"x\", \"title\": \"X\", "
                       "\"host\": \"a.b\", \"request\": \"q\", \"results\": \"r\"}]}"));
    CHECK(!manifest_ok("{\"id\": \"a\", \"module\": \"m.wasm\", \"search_providers\": {}}"));
    CHECK(manifest_ok("{\"id\": \"a\", \"search_providers\": []}"));
}

static Extension *brave(void) {
    char error[300];
    Extension *ext = extension_load(WYE_SOURCE_DIR "/extensions/search-brave", error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    return ext;
}

TEST(extension_search_example_writes_the_request) {
    Extension *ext = brave();
    if (!ext) return;
    CHECK(!ext->native);
    CHECK_EQ(ext->search_provider_count, 1);
    CHECK_STR(ext->search_providers[0].host, S("api.search.brave.com"));
    CHECK_STR(ext->search_providers[0].key_env, S("BRAVE_SEARCH_API_KEY"));
    Arena *arena = arena_new(0);
    Str path, error;
    CHECK(extension_search_request(ext, S("brave"), S("wye editor"), 8, arena, &path, &error));
    CHECK_STR(error, S(""));
    CHECK_STR(path, S("/res/v1/web/search?count=8&q=wye%20editor"));
    // Nothing of a query can end its value or add another.
    CHECK(extension_search_request(ext, S("brave"), S("a&count=99#x/?=+\"<é>\n"), 20, arena, &path,
                                   &error));
    CHECK_STR(path, S("/res/v1/web/search?count=20&q=a%26count%3D99%23x%2F%3F%3D%2B%22%3C%C3%A9%3E"
                      "%0A"));
    CHECK(extension_search_request(ext, S("brave"), S("-._~Az09"), 1, arena, &path, &error));
    CHECK_STR(path, S("/res/v1/web/search?count=1&q=-._~Az09"));
    CHECK(extension_search_request(ext, S("brave"), S(""), 1, arena, &path, &error));
    CHECK_STR(path, S("/res/v1/web/search?count=1&q="));

    CHECK(!extension_search_request(ext, S("other"), S("q"), 8, arena, &path, &error));
    CHECK_STR(error, S("no such search provider"));
    CHECK_STR(path, S(""));
    // A query is text, and a thousand bytes of it at most.
    CHECK(!extension_search_request(ext, S("brave"), S("\xff"), 8, arena, &path, &error));
    CHECK(error.len > 0);
    char *big = arena_alloc_n(arena, char, 1001);
    memset(big, 'a', 1001);
    CHECK(extension_search_request(ext, S("brave"), (Str){big, 1000}, 8, arena, &path, &error));
    CHECK_EQ(path.len, strlen("/res/v1/web/search?count=8&q=") + 1000);
    CHECK(!extension_search_request(ext, S("brave"), (Str){big, 1001}, 8, arena, &path, &error));
    arena_free(arena);
    extension_free(ext);
}

TEST(extension_search_example_reads_the_results) {
    Extension *ext = brave();
    if (!ext) return;
    Arena *arena = arena_new(0);
    ExtSearchResult *r;
    u32 n;
    Str error;
    Str body = S(
        "{\"type\": \"search\", \"query\": {\"original\": \"wye\", \"more\": [1, {\"a\": null}]},\n"
        " \"web\": {\"type\": \"search\", \"results\": [\n"
        "  {\"title\": \"Wye \\u2014 an editor\", \"url\": \"https:\\/\\/wye.example\\/a?b=1\",\n"
        "   \"is_source_local\": false, \"description\": \"A <strong>code<\\/strong> editor "
        "\\ud83d\\ude00 \\\"quoted\\\"\\n2 < 3\", \"profile\": {\"name\": \"x\"}},\n"
        "  {\"url\": \"http://second.example/\", \"title\": \"Second\", \"age\": 3},\n"
        "  {\"title\": 7, \"url\": \"https://third.example/\", \"description\": null},\n"
        "  {}\n"
        " ]}, \"after\": true}");
    CHECK(extension_search_results(ext, S("brave"), body, arena, &r, &n, &error));
    CHECK_STR(error, S(""));
    CHECK_EQ(n, 4);
    if (n == 4) {
        CHECK_STR(r[0].title, S("Wye \xe2\x80\x94 an editor"));
        CHECK_STR(r[0].url, S("https://wye.example/a?b=1"));
        CHECK_STR(r[0].extract, S("A code editor \xf0\x9f\x98\x80 \"quoted\"\n2 < 3"));
        CHECK_STR(r[1].title, S("Second"));
        CHECK_STR(r[1].url, S("http://second.example/"));
        CHECK_STR(r[1].extract, S(""));
        // A field that is not a string is an empty one.
        CHECK_STR(r[2].title, S(""));
        CHECK_STR(r[2].url, S("https://third.example/"));
        CHECK_STR(r[2].extract, S(""));
        CHECK_STR(r[3].url, S(""));
    }

    // Half of a pair is no character; a pair that is whole is one.
    CHECK(extension_search_results(
        ext, S("brave"),
        S("{\"web\":{\"results\":[{\"title\":\"a\\ud83dz\\ude00\\u00e9\\u0041\",\"url\":\"\"}]}}"),
        arena, &r, &n, &error));
    CHECK_EQ(n, 1);
    if (n == 1)
        CHECK_STR(r[0].title, S("a\xef\xbf\xbdz\xef\xbf\xbd\xc3\xa9"
                                "A"));

    // No results, and answers that are something else: none, and no failure.
    static const char *const k_none[] = {
        "{\"web\": {\"results\": []}}",
        "{\"web\": {}}",
        "{}",
        "{\"news\": {\"results\": [{\"title\": \"n\", \"url\": \"https://n.example/\"}]}}",
        "",
        "[]",
        "{\"web\": 3}",
        "{\"web\": {\"results\": {}}}",
        "not json",
        "{\"web\": {\"results\": [",
    };
    for (usize i = 0; i < ARRAY_LEN(k_none); i++) {
        CHECK(extension_search_results(ext, S("brave"), str_from_cstr(k_none[i]), arena, &r, &n,
                                       &error));
        CHECK_EQ(n, 0);
    }
    // What was read before an answer breaks is kept; the broken result is not.
    CHECK(extension_search_results(
        ext, S("brave"),
        S("{\"web\":{\"results\":[{\"title\":\"one\",\"url\":\"https://a.example/\"},"
          "{\"title\":\"two\",\"url\":\"https://b.exa"),
        arena, &r, &n, &error));
    CHECK_EQ(n, 1);
    if (n == 1) CHECK_STR(r[0].title, S("one"));
    // An escape JSON does not have, and a control character in a string.
    CHECK(extension_search_results(ext, S("brave"),
                                   S("{\"web\":{\"results\":[{\"title\":\"a\\xb\"}]}}"), arena, &r,
                                   &n, &error));
    CHECK_EQ(n, 0);
    CHECK(extension_search_results(ext, S("brave"),
                                   S("{\"web\":{\"results\":[{\"title\":\"a\nb\"}]}}"), arena, &r,
                                   &n, &error));
    CHECK_EQ(n, 0);

    CHECK(!extension_search_results(ext, S("nobody"), S("{}"), arena, &r, &n, &error));
    CHECK_STR(error, S("no such search provider"));
    arena_free(arena);
    extension_free(ext);
}

// What a provider hands back is bounded here, whatever the answer holds.
TEST(extension_search_results_are_bounded) {
    Extension *ext = brave();
    if (!ext) return;
    Arena *arena = arena_new(0);
    Array(char) body = {0};
    const char *open = "{\"web\":{\"results\":[";
    array_append(&body, open, strlen(open));
    for (u32 i = 0; i < 30; i++) {
        char item[100];
        int len = snprintf(item, sizeof item, "%s{\"title\":\"t%u\",\"url\":\"https://e/%u\"}",
                           i ? "," : "", i, i);
        array_append(&body, item, (usize)len);
    }
    // A last one with a title of 5000 bytes.
    const char *last = ",{\"url\":\"https://long/\",\"title\":\"";
    array_append(&body, last, strlen(last));
    for (u32 i = 0; i < 5000; i++) array_push(&body, 'x');
    array_append(&body, "\"}]}}", 5);

    ExtSearchResult *r;
    u32 n;
    Str error;
    CHECK(extension_search_results(ext, S("brave"), (Str){body.items, body.len}, arena, &r, &n,
                                   &error));
    CHECK_EQ(n, EXT_SEARCH_RESULTS_MAX);
    if (n) CHECK_STR(r[n - 1].title, S("t19"));

    // The long one alone: its title cut, the rest whole.
    usize from = 0;
    for (usize i = 0; i + 6 < body.len; i++)
        if (!memcmp(body.items + i, ",{\"url", 6)) from = i + 1;
    Str one =
        str_fmt(arena, "{\"web\":{\"results\":[%.*s", (int)(body.len - from), body.items + from);
    CHECK(extension_search_results(ext, S("brave"), one, arena, &r, &n, &error));
    CHECK_EQ(n, 1);
    if (n == 1) {
        CHECK_EQ(r[0].title.len, EXT_SEARCH_FIELD_MAX);
        CHECK_STR(r[0].url, S("https://long/"));
    }

    // An answer larger than 2 MiB is not handed to the module at all.
    usize big_len = (2u << 20) + 1;
    char *big = malloc(big_len);
    memset(big, ' ', big_len);
    CHECK(!extension_search_results(ext, S("brave"), (Str){big, big_len}, arena, &r, &n, &error));
    CHECK(str_find(error, S("2 MiB")) != STR_NPOS);
    CHECK(
        extension_search_results(ext, S("brave"), (Str){big, big_len - 1}, arena, &r, &n, &error));
    CHECK_EQ(n, 0);
    free(big);
    array_free(&body);
    arena_free(arena);
    extension_free(ext);
}

// Nesting deeper than a real answer has stops the reading; it does not run the module out of
// its stack.
TEST(extension_search_results_survive_deep_nesting) {
    Extension *ext = brave();
    if (!ext) return;
    Arena *arena = arena_new(0);
    Array(char) body = {0};
    const char *open = "{\"web\":{\"results\":[{\"title\":\"a\",\"url\":\"https://a/\"},{\"x\":";
    array_append(&body, open, strlen(open));
    for (u32 i = 0; i < 5000; i++) array_push(&body, '[');
    ExtSearchResult *r;
    u32 n;
    Str error;
    CHECK(extension_search_results(ext, S("brave"), (Str){body.items, body.len}, arena, &r, &n,
                                   &error));
    CHECK_STR(error, S(""));
    CHECK_EQ(n, 1);
    array_free(&body);
    arena_free(arena);
    extension_free(ext);
}

// A command of a module that also has providers sees no input, and what it writes as a path
// or a result goes nowhere; a provider that is given a document's API reads an empty one.
TEST(extension_search_api_is_apart_from_commands) {
    Extension *ext = extension_load(WYE_SOURCE_DIR "/extensions/example", NULL, 0);
    CHECK(ext != NULL);
    if (!ext) return;
    Arena *arena = arena_new(0);
    Str path, error;
    CHECK(!extension_search_request(ext, S("uppercase"), S("q"), 8, arena, &path, &error));
    CHECK_STR(error, S("no such search provider"));
    arena_free(arena);
    extension_free(ext);
}

// --- runs: the API of version 2 -----------------------------------------------------

// One call of an import of module "wye" with constant arguments. With `checks`
// the command stops when the answer is not `want`, after logging which call.
typedef struct Call {
    const char *name;
    u32 nargs;
    i32 args[9];
    bool checks;
    i32 want;
} Call;

#define ASK(name, want, ...)                                                                       \
    {name, sizeof((i32[]){__VA_ARGS__}) / sizeof(i32), {__VA_ARGS__}, true, want}
#define SAY(name, ...) {name, sizeof((i32[]){__VA_ARGS__}) / sizeof(i32), {__VA_ARGS__}, false, 0}

enum { DATA_AT = 16, LABELS_AT = 32768, LABEL_LEN = 8 };

static bool call_returns(const char *name) {
    return strcmp(name, "output") && strcmp(name, "message") && strcmp(name, "log");
}

// A module of API version 2 whose command "cmd" makes these calls in turn.
// `data` sits at address DATA_AT of its one page of memory.
static Extension *script_extension(const Call *calls, u32 count, Str data, const char *manifest) {
    WasmBuild b = {0};
    u32 none = wb_type(&b, "", "");
    u32 imports[64], import_count = 0;
    const char *names[64];
    u32 log = wb_import(&b, "wye", "log", wb_type(&b, "ii", ""));
    names[import_count] = "log";
    imports[import_count++] = log;
    u32 index_of[EXT_MAX_WAITS + 100];
    ASSERT(count <= ARRAY_LEN(index_of));
    for (u32 i = 0; i < count; i++) {
        u32 k = 0;
        while (k < import_count && strcmp(names[k], calls[i].name)) k++;
        if (k == import_count) {
            ASSERT(import_count < ARRAY_LEN(imports));
            char params[12] = "";
            memset(params, 'i', calls[i].nargs);
            bool returns = call_returns(calls[i].name);
            names[import_count] = calls[i].name;
            imports[import_count++] =
                wb_import(&b, "wye", calls[i].name, wb_type(&b, params, returns ? "i" : ""));
        }
        index_of[i] = imports[k];
    }
    wb_memory(&b, 1, 1);
    wb_data(&b, DATA_AT, data.ptr, (u32)data.len);
    ByteBuf labels = {0}, code = {0};
    for (u32 i = 0; i < count; i++) {
        char label[LABEL_LEN + 1];
        snprintf(label, sizeof label, "call %-3u", i);
        wb_bytes(&labels, label, LABEL_LEN);
        for (u32 k = 0; k < calls[i].nargs; k++) {
            wb_byte(&code, 0x41);
            wb_s64(&code, calls[i].args[k]);
        }
        wb_byte(&code, 0x10);
        wb_u32(&code, index_of[i]);
        if (!call_returns(calls[i].name)) continue;
        if (!calls[i].checks) {
            wb_byte(&code, 0x1A); // drop
            continue;
        }
        // if (answer != want) { log(label); unreachable; }
        wb_byte(&code, 0x41);
        wb_s64(&code, calls[i].want);
        wb_bytes(&code, (const u8[]){0x47, 0x04, 0x40, 0x41}, 4);
        wb_s64(&code, (i32)(LABELS_AT + i * LABEL_LEN));
        wb_bytes(&code, (const u8[]){0x41, LABEL_LEN, 0x10}, 3);
        wb_u32(&code, log);
        wb_bytes(&code, (const u8[]){0x00, 0x0B}, 2);
    }
    wb_byte(&code, 0x0B);
    if (labels.len) wb_data(&b, LABELS_AT, labels.items, (u32)labels.len);
    wb_export(&b, "cmd", 0, wb_func(&b, none, "", code.items, code.len));
    array_free(&code);
    array_free(&labels);
    ByteBuf bytes = wb_finish(&b);

    char dir[64], error[300];
    temp_dir(dir, sizeof dir);
    if (!manifest)
        manifest = "{ \"id\": \"script\", \"api\": 2, \"module\": \"m.wasm\","
                   " \"commands\": [ {\"id\": \"cmd\", \"title\": \"Cmd\"} ] }";
    write_at(dir, "extension.json", str_from_cstr(manifest));
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    Extension *ext = extension_load(dir, error, sizeof error);
    if (!ext) test_fail(__FILE__, __LINE__, "not loaded: %s", error);
    remove_all(dir);
    return ext;
}

static ExtDocInput doc_input(u64 id, const char *text, const char *relative,
                             const ExtRange *selections, u32 selection_count) {
    Buffer *buf = buf_new(1, str_from_cstr(text));
    ExtDocInput in = {.id = id, .snap = buf_snapshot(buf), .language = S("markdown")};
    buf_free(buf);
    in.relative = str_from_cstr(relative);
    if (*relative) {
        static char paths[8][64];
        snprintf(paths[id % 8], sizeof paths[0], "/project/%s", relative);
        in.path = str_from_cstr(paths[id % 8]);
    }
    in.selections = selections;
    in.selection_count = selection_count;
    return in;
}

// The caller of a run: answers in turn, and keeps what it was asked and told.
typedef struct Driver {
    ExtAnswer answers[40];
    u32 answer_count, asked;
    ExtAsk kinds[40];
    char texts[40][120], details[40][120];
    char message[400], log[2000], output[2000];
    u32 steps;
} Driver;

static void driver_told(Driver *d, ExtRun *run) {
    u32 count;
    const ExtTelling *told = ext_run_tellings(run, &count);
    for (u32 i = 0; i < count; i++) {
        char *to = told[i].kind == EXT_TELL_MESSAGE ? d->message
                   : told[i].kind == EXT_TELL_LOG   ? d->log
                                                    : d->output;
        usize cap = told[i].kind == EXT_TELL_MESSAGE ? sizeof d->message : sizeof d->log;
        usize have = told[i].kind == EXT_TELL_MESSAGE ? 0 : strlen(to);
        snprintf(to + have, cap - have, "%.*s", STR_ARG(told[i].text));
    }
}

static ExtStep drive(ExtRun *run, Driver *d) {
    for (;;) {
        ExtStep step = ext_run_step(run);
        d->steps++;
        driver_told(d, run);
        if (step != EXT_STEP_ASKS) return step;
        const ExtRequest *r = ext_run_request(run);
        u32 at = d->asked++;
        if (at >= d->answer_count) {
            ext_run_answer(run, &(ExtAnswer){.cancelled = true});
            if (at < ARRAY_LEN(d->kinds)) d->kinds[at] = r->kind;
            continue;
        }
        d->kinds[at] = r->kind;
        snprintf(d->texts[at], sizeof d->texts[at], "%.*s", STR_ARG(r->text));
        snprintf(d->details[at], sizeof d->details[at], "%.*s", STR_ARG(r->detail));
        ext_run_answer(run, &d->answers[at]);
    }
}

// Runs the calls against the documents; the run is the caller's to free.
static ExtRun *script_run(Extension *ext, const ExtRunInput *input, Driver *d, ExtStep want) {
    char error[300];
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 2000000;
    ExtRun *run = ext_run_new(ext, S("cmd"), S("Cmd"), input, &limits, error, sizeof error);
    if (!run) test_fail(__FILE__, __LINE__, "no run: %s", error);
    if (!run) return NULL;
    ExtStep step = drive(run, d);
    if (step != want)
        test_fail(__FILE__, __LINE__, "the run ended as %d: %s; log: %s", (int)step,
                  ext_run_error(run), d->log);
    return run;
}

TEST(ext_run_reads_its_documents) {
    // "héllo", 6 bytes; the second document is the active one.
    ExtRange sel[] = {{1, 3}, {6, 6}};
    ExtDocInput docs[] = {doc_input(7, "first", "a.md", NULL, 0),
                          doc_input(8, "h\xC3\xA9llo", "notes/b.md", sel, 2),
                          doc_input(9, "untitled", "", NULL, 0)};
    docs[1].dirty = true;
    ExtRunInput input = {.docs = docs, .doc_count = 3, .active = 2};
    Call calls[] = {
        ASK("doc_active", 2),
        ASK("doc_event", 0),
        ASK("doc_count", 3),
        ASK("doc_at", 1, 0),
        ASK("doc_at", 3, 2),
        ASK("doc_at", 0, 3),
        ASK("doc_len", 6, 2),
        ASK("doc_len", 5, 1),
        ASK("doc_dirty", 1, 2),
        ASK("doc_dirty", 0, 1),
        ASK("doc_selection_count", 2, 2),
        ASK("doc_selection_start", 1, 2, 0),
        ASK("doc_selection_end", 3, 2, 0),
        ASK("doc_selection_end", 6, 2, 1),
        ASK("doc_selection_end", 0, 2, 2),
        ASK("doc_selection_count", 0, 1),
        // Read into 1000: all of it, then from an offset, then past the end.
        ASK("doc_read", 6, 2, 0, 1000, 100),
        SAY("output", 1000, 6),
        ASK("doc_read", 2, 2, 4, 1000, 100),
        ASK("doc_read", 0, 2, 6, 1000, 100),
        ASK("doc_read", 3, 2, 0, 1000, 3),
        // The path inside the project; what fits is copied, the whole length answered.
        ASK("doc_path", 10, 2, 2000, 100),
        SAY("output", 2000, 10),
        ASK("doc_path", 10, 2, 2100, 5),
        SAY("output", 2100, 5),
        ASK("doc_language", 8, 2, 2200, 100),
        // An untitled document has no path.
        ASK("doc_path", 0, 3, 2000, 100),
        // No such handle: nothing, never a trap.
        ASK("doc_len", 0, 0),
        ASK("doc_len", 0, 4),
        ASK("doc_len", 0, -1),
        ASK("doc_read", 0, 4, 0, 1000, 10),
        ASK("doc_path", 0, 9, 2000, 100),
        ASK("doc_language", 0, 0, 2000, 100),
        ASK("doc_dirty", 0, 4),
        ASK("doc_selection_count", 0, 4),
        ASK("doc_selection_start", 0, 4, 0),
        ASK("doc_replace", 0, 4, 0, 0, DATA_AT, 1),
        ASK("doc_select", 0, 4, DATA_AT, 1),
        ASK("doc_show", 0, 4),
        ASK("doc_save", 0, 4),
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), S("x"), NULL);
    Driver d = {0};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(d.output), S("h\xC3\xA9llonotes/b.mdnotes"));
    CHECK_EQ(ext_run_effects(run)->doc_count, 0);
    CHECK_EQ(d.asked, 0);
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_edits_selects_shows_and_saves) {
    // "héllo wörld": é is bytes 1-2, ö bytes 8-9. Ranges for doc_select sit in the data.
    ExtDocInput docs[] = {doc_input(7, "one two", "a.md", NULL, 0),
                          doc_input(8, "h\xC3\xA9llo w\xC3\xB6rld", "b.md", NULL, 0),
                          doc_input(9, "", "", NULL, 0)};
    ExtRunInput input = {.docs = docs, .doc_count = 3, .active = 1};
    const u8 data[] = {'A', 'B', 0xFF, 0,               // 16: text; byte 18 is not UTF-8
                       0,   0,   0,    0, 3,  0, 0, 0,  // 20: the range 0-3
                       7,   0,   0,    0, 7,  0, 0, 0,  // 28: a cursor at 7
                       2,   0,   0,    0, 3,  0, 0, 0,  // 36: through é
                       5,   0,   0,    0, 4,  0, 0, 0,  // 44: backwards
                       0,   0,   0,    0, 99, 0, 0, 0}; // 52: past the end
    Call calls[] = {
        ASK("doc_replace", 1, 2, 7, 13, DATA_AT, 2), // "wörld" -> "AB"
        ASK("doc_replace", 1, 1, 0, 3, DATA_AT, 1),  // in the other: "one" -> "A"
        ASK("doc_replace", 1, 1, 4, 4, DATA_AT + 1, 1),
        // Refused: through a character, backwards, past the end, not UTF-8.
        ASK("doc_replace", 0, 2, 2, 3, DATA_AT, 1),
        ASK("doc_replace", 0, 2, 5, 4, DATA_AT, 1),
        ASK("doc_replace", 0, 2, 0, 14, DATA_AT, 1),
        ASK("doc_replace", 0, 2, 0, 1, DATA_AT + 1, 2),
        // Selections: two ranges of the first document, as it was read.
        ASK("doc_select", 1, 1, 20, 2),
        ASK("doc_select", 0, 2, 36, 1),
        ASK("doc_select", 0, 2, 44, 1),
        ASK("doc_select", 0, 2, 52, 1),
        ASK("doc_select", 0, 1, 20, 0),
        ASK("doc_select", 0, 1, 20, 1001),
        // Shown in the order asked; the last call for a document is its turn.
        ASK("doc_show", 1, 2),
        ASK("doc_show", 1, 1),
        ASK("doc_show", 1, 2),
        ASK("doc_save", 1, 1),
        // An untitled document has nowhere to be saved.
        ASK("doc_save", 0, 3),
    };
    Extension *ext =
        script_extension(calls, ARRAY_LEN(calls), (Str){(const char *)data, sizeof data}, NULL);
    Driver d = {0};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
    const ExtEffects *e = ext_run_effects(run);
    CHECK_EQ(e->doc_count, 2);
    if (e->doc_count == 2) {
        const ExtDocEffects *a = &e->docs[0], *b = &e->docs[1];
        CHECK_EQ(a->id, 7);
        CHECK_EQ(a->edit_count, 2);
        CHECK_EQ(a->edits[0].start, 0);
        CHECK_EQ(a->edits[0].end, 3);
        CHECK_STR(a->edits[0].text, S("A"));
        CHECK_STR(a->edits[1].text, S("B"));
        CHECK_EQ(a->selection_count, 2);
        CHECK_EQ(a->selections[0].end, 3);
        CHECK_EQ(a->selections[1].start, 7);
        CHECK(a->save);
        CHECK_EQ(a->show, 2);
        CHECK(a->snap != NULL);
        CHECK_EQ(b->id, 8);
        CHECK_EQ(b->edit_count, 1);
        CHECK_EQ(b->edits[0].start, 7);
        CHECK_STR(b->edits[0].text, S("AB"));
        CHECK_EQ(b->selection_count, 0);
        CHECK(!b->save);
        CHECK_EQ(b->show, 3);
    }
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_opens_and_creates_documents) {
    ExtDocInput docs[] = {doc_input(7, "open", "a.md", NULL, 0)};
    ExtRunInput input = {.docs = docs, .doc_count = 1, .active = 1};
    // 16 "a.md" 20 "src/b.c" 27 "../x" 31 "/etc/p" 37 "new.md" 43 0xFF 44 "gone.c" 50 "N"
    Str data = S("a.mdsrc/b.c../x/etc/pnew.md\xFFgone.cN");
    Call calls[] = {
        ASK("doc_open", 1, 16, 4), // open already: no question
        ASK("doc_open", 2, 20, 7), // asked for
        ASK("doc_open", 2, 20, 7), // and known from then on
        ASK("doc_len", 3, 2),
        ASK("doc_open", 0, 44, 6), // asked for, and not there
        // Never asked for: outside the project, not UTF-8, empty.
        ASK("doc_open", 0, 27, 4),
        ASK("doc_open", 0, 31, 6),
        ASK("doc_open", 0, 43, 1),
        ASK("doc_open", 0, 16, 0),
        ASK("doc_create", 0, 27, 4),
        ASK("doc_create", 0, 43, 1),
        // A file that is open, or that exists, is not created.
        ASK("doc_create", 0, 16, 4),
        ASK("doc_create", 0, 44, 6),
        ASK("doc_create", 3, 37, 6),
        ASK("doc_create", 0, 37, 6), // once
        ASK("doc_open", 3, 37, 6),   // it is a document of the run now
        ASK("doc_len", 0, 3),
        ASK("doc_replace", 1, 3, 0, 0, 50, 1),
        ASK("doc_path", 6, 3, 2000, 100),
        ASK("doc_save", 1, 3),
        ASK("doc_count", 1), // the open ones, not those of the run
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, NULL);
    ExtDocInput opened = doc_input(11, "b!!", "src/b.c", NULL, 0);
    Driver d = {.answers = {{.doc = &opened}, {.cancelled = true}, {.value = 0}, {.value = 1}},
                .answer_count = 4};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
    CHECK_EQ(d.asked, 4);
    CHECK_EQ(d.kinds[0], EXT_ASK_OPEN);
    CHECK_STR(str_from_cstr(d.texts[0]), S("src/b.c"));
    CHECK_STR(str_from_cstr(d.texts[1]), S("gone.c"));
    CHECK_EQ(d.kinds[2], EXT_ASK_CREATE);
    CHECK_STR(str_from_cstr(d.texts[3]), S("new.md"));
    const ExtEffects *e = ext_run_effects(run);
    CHECK_EQ(e->doc_count, 1);
    if (e->doc_count == 1) {
        CHECK_EQ(e->docs[0].id, 0);
        CHECK_STR(e->docs[0].path, S("new.md"));
        CHECK(e->docs[0].snap == NULL);
        CHECK_EQ(e->docs[0].edit_count, 1);
        CHECK(e->docs[0].save);
    }
    ext_run_free(run);
    extension_free(ext);

    // A created document is an effect even when nothing was written in it.
    Call bare[] = {ASK("doc_create", 2, 37, 6)};
    ext = script_extension(bare, 1, data, NULL);
    ExtDocInput again[] = {doc_input(7, "open", "a.md", NULL, 0)};
    input.docs = again;
    Driver d2 = {.answers = {{.value = 1}}, .answer_count = 1};
    run = script_run(ext, &input, &d2, EXT_STEP_DONE);
    CHECK_EQ(ext_run_effects(run)->doc_count, 1);
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_opens_a_bounded_number_of_documents) {
    Call calls[EXT_MAX_OPENED + 2];
    char data[(EXT_MAX_OPENED + 2) * 2];
    for (u32 i = 0; i < ARRAY_LEN(calls); i++) {
        data[2 * i] = 'a' + (char)(i / 26), data[2 * i + 1] = 'a' + (char)(i % 26);
        bool fits = i < EXT_MAX_OPENED;
        calls[i] = (Call)ASK(i % 2 ? "doc_open" : "doc_create", fits ? (i32)i + 1 : 0,
                             DATA_AT + 2 * (i32)i, 2);
    }
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), (Str){data, sizeof data}, NULL);
    // Every question is answered with yes, or with a document: once the answers end the
    // driver cancels, which nothing should reach.
    ExtRun *run = ext_run_new(ext, S("cmd"), S("Cmd"), NULL, NULL, NULL, 0);
    u32 asked = 0;
    ExtStep step;
    while ((step = ext_run_step(run)) == EXT_STEP_ASKS) {
        ExtDocInput doc = doc_input(100 + asked, "x", ext_run_request(run)->text.ptr, NULL, 0);
        bool open = ext_run_request(run)->kind == EXT_ASK_OPEN;
        ext_run_answer(run, &(ExtAnswer){.value = 1, .doc = open ? &doc : NULL});
        if (!open) snapshot_free(&doc.snap);
        asked++;
    }
    CHECK_EQ(step, EXT_STEP_DONE);
    CHECK_EQ(asked, EXT_MAX_OPENED);
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_asks_the_person) {
    // 16 "Title" 21 "init" 25 "one\ntwo\nthree" 38 "two\nlines" 47 0xFF
    Str data = S("Titleinitone\ntwo\nthreetwo\nlines\xFF");
    Call calls[] = {
        ASK("prompt", 6, 16, 5, 21, 4, 1000, 100),
        SAY("output", 1000, 6),
        // Too small a place: what fits, and the whole length.
        ASK("prompt", 6, 16, 5, 21, 0, 1100, 3),
        SAY("output", 1100, 3),
        ASK("prompt", -1, 16, 5, 21, 4, 1000, 100), // closed
        ASK("prompt", 0, 16, 5, 21, 4, 1000, 100),  // answered with nothing
        ASK("pick", 2, 16, 5, 25, 13),
        ASK("pick", -1, 16, 5, 25, 13),
        ASK("confirm", 1, 16, 5),
        ASK("confirm", 0, 16, 5),
        ASK("confirm", -1, 16, 5),
        // Never shown: no title, a title of two lines, not UTF-8, no items.
        ASK("prompt", -1, 16, 0, 21, 4, 1000, 100),
        ASK("prompt", -1, 38, 9, 21, 4, 1000, 100),
        ASK("prompt", -1, 16, 5, 38, 9, 1000, 100),
        ASK("prompt", -1, 47, 1, 21, 4, 1000, 100),
        ASK("pick", -1, 16, 5, 25, 0),
        ASK("pick", -1, 16, 5, 47, 1),
        ASK("confirm", -1, 38, 9),
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, NULL);
    Driver d = {.answers = {{.text = S("answer")},
                            {.text = S("answer")},
                            {.cancelled = true, .text = S("ignored")},
                            {.text = S("")},
                            {.value = 2},
                            {.cancelled = true, .value = 1},
                            {.value = 1},
                            {.value = 0},
                            {.cancelled = true}},
                .answer_count = 9};
    ExtRun *run = script_run(ext, NULL, &d, EXT_STEP_DONE);
    CHECK_EQ(d.asked, 9);
    CHECK_EQ(d.kinds[0], EXT_ASK_PROMPT);
    CHECK_STR(str_from_cstr(d.texts[0]), S("Title"));
    CHECK_STR(str_from_cstr(d.details[0]), S("init"));
    CHECK_STR(str_from_cstr(d.details[1]), S(""));
    CHECK_EQ(d.kinds[4], EXT_ASK_PICK);
    CHECK_STR(str_from_cstr(d.details[4]), S("one\ntwo\nthree"));
    CHECK_EQ(d.kinds[6], EXT_ASK_CONFIRM);
    CHECK_STR(str_from_cstr(d.output), S("answerans"));
    ext_run_free(run);
    extension_free(ext);

    // A run asks a bounded number of times; past it, the answer is "cancelled".
    Call many[EXT_MAX_ASKS + 3];
    for (u32 i = 0; i < ARRAY_LEN(many); i++)
        many[i] = (Call)ASK("confirm", i < EXT_MAX_ASKS ? 1 : -1, 16, 5);
    ext = script_extension(many, ARRAY_LEN(many), data, NULL);
    Driver d2 = {.answer_count = ARRAY_LEN(d2.answers)};
    for (u32 i = 0; i < ARRAY_LEN(d2.answers); i++) d2.answers[i].value = 1;
    run = script_run(ext, NULL, &d2, EXT_STEP_DONE);
    CHECK_EQ(d2.asked, EXT_MAX_ASKS);
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_lists_files) {
    // 16 "**/*.c" 22 two lines 31 0xFF
    Str data = S("**/*.ctwo\nlines\xFF");
    Call calls[] = {
        ASK("files", 11, 16, 6, 1000, 100),
        SAY("output", 1000, 11),
        ASK("files", 11, 16, 6, 1000, 3),
        ASK("files", 0, 16, 6, 1000, 100), // the host cannot list
        // Never asked: no glob, two lines, not UTF-8.
        ASK("files", 0, 16, 0, 1000, 100),
        ASK("files", 0, 22, 9, 1000, 100),
        ASK("files", 0, 31, 1, 1000, 100),
        // A place outside the memory for the answer: the length alone.
        ASK("files", 11, 16, 6, 65530, 100),
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, NULL);
    Driver d = {.answers = {{.text = S("a.c\nsrc/b.c")},
                            {.text = S("a.c\nsrc/b.c")},
                            {.cancelled = true, .text = S("a.c")},
                            {.text = S("a.c\nsrc/b.c")}},
                .answer_count = 4};
    ExtRun *run = script_run(ext, NULL, &d, EXT_STEP_DONE);
    CHECK_EQ(d.asked, 4);
    CHECK_EQ(d.kinds[0], EXT_ASK_FILES);
    CHECK_STR(str_from_cstr(d.texts[0]), S("**/*.c"));
    CHECK_STR(str_from_cstr(d.output), S("a.c\nsrc/b.c"));
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_keeps_state_and_reads_settings) {
    const char *manifest =
        "{ \"id\": \"script\", \"api\": 2, \"module\": \"m.wasm\","
        " \"commands\": [ {\"id\": \"cmd\", \"title\": \"Cmd\"} ],"
        " \"settings\": { \"folder\": {\"type\": \"string\", \"default\": \"notes\"},"
        "   \"width\": {\"type\": \"number\", \"default\": 80},"
        "   \"on\": {\"type\": \"boolean\", \"default\": true} } }";
    // 16 "count" 21 "seen" 25 "12" 27 "folder" 33 "width" 38 "on" 40 "other" 45 0xFF
    Str data = S("countseen12folderwidthonother\xFF");
    Call calls[] = {
        ASK("state_get", 1, 16, 5, 1000, 100), // what the project kept: "7"
        SAY("output", 1000, 1),
        ASK("state_get", 0, 21, 4, 1000, 100), // never set
        ASK("state_set", 1, 16, 5, 25, 2),
        ASK("state_get", 2, 16, 5, 1000, 100), // a run reads what it wrote
        SAY("output", 1000, 2),
        ASK("state_set", 1, 21, 4, 25, 1),
        ASK("state_set", 1, 21, 4, 25, 0), // emptied: an effect all the same
        // Refused: no key, a key that is not UTF-8, a value that is not.
        ASK("state_set", 0, 16, 0, 25, 2),
        ASK("state_set", 0, 45, 1, 25, 2),
        ASK("state_set", 0, 16, 5, 45, 1),
        ASK("state_get", 0, 45, 1, 1000, 100),
        // Settings: the person's value, the manifest's default, numbers and booleans as text.
        ASK("setting", 5, 27, 6, 2000, 100),
        SAY("output", 2000, 5),
        ASK("setting", 2, 33, 5, 2000, 100),
        SAY("output", 2000, 2),
        ASK("setting", 4, 38, 2, 2000, 100),
        SAY("output", 2000, 4),
        ASK("setting", 0, 40, 5, 2000, 100), // not declared
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, manifest);
    CHECK_EQ(ext->setting_count, 3);
    Arena *arena = arena_new(0);
    // A value of another type than declared is not the person's value: the default holds.
    const JsonValue *settings =
        json_parse(arena, S("{\"folder\": \"mine!\", \"width\": \"wide\", \"other\": 1}"), NULL);
    ExtStateEntry state[] = {{S("count"), S("7")}};
    ExtRunInput input = {.state = state, .state_count = 1, .settings = settings};
    Driver d = {0};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(d.output), S("712mine!80true"));
    const ExtEffects *e = ext_run_effects(run);
    CHECK_EQ(e->state_count, 2);
    if (e->state_count == 2) {
        CHECK_STR(e->state[0].key, S("count"));
        CHECK_STR(e->state[0].value, S("12"));
        CHECK_STR(e->state[1].key, S("seen"));
        CHECK_STR(e->state[1].value, S(""));
    }
    ext_run_free(run);
    extension_free(ext);
    arena_free(arena);
}

TEST(ext_run_that_fails_changes_nothing) {
    ExtDocInput docs[] = {doc_input(7, "text", "a.md", NULL, 0)};
    ExtRunInput input = {.docs = docs, .doc_count = 1, .active = 1};
    Str data = S("Akey");
    // An edit, a state, a message; then the answer to a question is not the one expected.
    Call calls[] = {ASK("doc_replace", 1, 1, 0, 0, 16, 1), ASK("state_set", 1, 17, 3, 16, 1),
                    SAY("message", 16, 1), ASK("confirm", 1, 16, 1)};
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, NULL);
    Driver d = {.answers = {{.value = 0}}, .answer_count = 1};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_FAILED);
    CHECK(strstr(ext_run_error(run), "Cmd stopped: unreachable") != NULL);
    CHECK_EQ(ext_run_effects(run)->doc_count, 0);
    CHECK_EQ(ext_run_effects(run)->state_count, 0);
    // What it said before it failed was heard: that is how its author finds out.
    CHECK_STR(str_from_cstr(d.message), S("A"));
    CHECK_STR(str_from_cstr(d.log), S("call 3  "));
    CHECK_EQ(ext_run_step(run), EXT_STEP_FAILED); // and it stays failed
    ext_run_free(run);

    // Freed while it waits for an answer: nothing leaks, nothing is applied.
    ExtDocInput more[] = {doc_input(7, "text", "a.md", NULL, 0)};
    input.docs = more;
    run = ext_run_new(ext, S("cmd"), S("Cmd"), &input, NULL, NULL, 0);
    CHECK_EQ(ext_run_step(run), EXT_STEP_ASKS);
    CHECK_EQ(ext_run_step(run), EXT_STEP_ASKS); // not answered yet: it still waits
    CHECK(ext_run_request(run) != NULL);
    ext_run_free(run);

    // No such function: no run, and the documents it was given are let go.
    ExtDocInput last[] = {doc_input(7, "text", "a.md", NULL, 0)};
    input.docs = last;
    char error[200];
    CHECK(ext_run_new(ext, S("missing"), S("Missing"), &input, NULL, error, sizeof error) == NULL);
    CHECK(strstr(error, "Missing") != NULL);
    extension_free(ext);
}

// Each stretch between two questions has the whole fuel: a run that waits for the person
// is not charged for it, and one that asks often is not cut short.
TEST(ext_run_fuel_is_per_stretch) {
    Call calls[12];
    for (u32 i = 0; i < ARRAY_LEN(calls); i++) calls[i] = (Call)ASK("confirm", 1, 16, 1);
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), S("Q"), NULL);
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 20; // a call and its check are 7 instructions
    ExtRun *run = ext_run_new(ext, S("cmd"), S("Cmd"), NULL, &limits, NULL, 0);
    ExtStep step;
    u32 asked = 0;
    while ((step = ext_run_step(run)) == EXT_STEP_ASKS) {
        ext_run_answer(run, &(ExtAnswer){.value = 1});
        asked++;
    }
    CHECK_EQ(step, EXT_STEP_DONE);
    CHECK_EQ(asked, 12);
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_run_tells_a_bounded_amount) {
    // 16: a line with a tab and a newline, then 0xFF.
    Str data = S("a\tb\nc\xFF");
    Call calls[] = {SAY("output", 16, 5), SAY("log", 16, 5), SAY("message", 16, 5),
                    SAY("output", 16, 6), // the broken end is dropped
                    SAY("output", 16, 0)};
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, NULL);
    Driver d = {0};
    ExtRun *run = script_run(ext, NULL, &d, EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(d.output), S("a\tb\nca\tb\nc"));
    CHECK_STR(str_from_cstr(d.log), S("a\tb\nc"));
    CHECK_STR(str_from_cstr(d.message), S("a b c"));
    ext_run_free(run);
    extension_free(ext);
}

TEST(ext_map_range_follows_the_edits) {
    // "0123456789": "23" -> "abcd", an insertion "XY" at 6, "89" -> "".
    Replacement edits[] = {{2, 4, S("abcd")}, {6, 6, S("XY")}, {8, 10, S("")}};
    struct {
        ExtRange in, out;
    } cases[] = {
        {{0, 0}, {0, 0}},   {{1, 2}, {1, 2}}, // before everything
        {{2, 4}, {2, 6}},                     // the replaced range: its replacement
        {{2, 2}, {2, 2}},                     // a cursor at its start stays before
        {{4, 4}, {6, 6}},                     // one at its end goes after
        {{3, 3}, {6, 6}},                     // one inside goes after
        {{3, 5}, {2, 7}},                     // a range from inside it starts before it
        {{0, 3}, {0, 6}},                     // one that ends inside it ends after it
        {{6, 6}, {10, 10}},                   // a cursor where text is inserted: after it
        {{5, 6}, {7, 10}},                    // a range that ends there takes it in
        {{6, 7}, {8, 11}},                    // and one that starts there too
        {{7, 8}, {11, 12}}, {{8, 10}, {12, 12}}, {{10, 10}, {12, 12}}, {{9, 9}, {12, 12}},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        ExtRange got = ext_map_range(edits, 3, cases[i].in);
        if (got.start != cases[i].out.start || got.end != cases[i].out.end)
            test_fail(__FILE__, __LINE__, "%u-%u became %u-%u", cases[i].in.start, cases[i].in.end,
                      got.start, got.end);
    }
    // Two edits that touch: the place between them stays between their texts.
    Replacement touching[] = {{0, 2, S("A")}, {2, 4, S("BCD")}};
    ExtRange first = ext_map_range(touching, 2, (ExtRange){0, 2});
    ExtRange second = ext_map_range(touching, 2, (ExtRange){2, 4});
    CHECK_EQ(first.start, 0);
    CHECK_EQ(first.end, 1);
    CHECK_EQ(second.start, 1);
    CHECK_EQ(second.end, 4);
    ExtRange none = ext_map_range(NULL, 0, (ExtRange){3, 5});
    CHECK_EQ(none.start, 3);
    CHECK_EQ(none.end, 5);

    Arena *arena = arena_new(0);
    Replacement apart[] = {{0, 2, S("A")}, {2, 4, S("BCD")}, {4, 4, S("E")}, {6, 7, S("F")}};
    u32 count;
    Replacement *joined = ext_join_edits(arena, apart, 4, &count);
    CHECK_EQ(count, 2);
    CHECK_EQ(joined[0].start, 0);
    CHECK_EQ(joined[0].end, 4);
    CHECK_STR(joined[0].text, S("ABCDE"));
    CHECK_EQ(joined[1].start, 6);
    CHECK_STR(joined[1].text, S("F"));
    CHECK_EQ(apart[0].end, 2); // the list it was given is left alone
    ext_join_edits(arena, NULL, 0, &count);
    CHECK_EQ(count, 0);
    arena_free(arena);
}

// A run read "one two three" and replaced "two"; meanwhile the person typed.
static Str rebased(Arena *arena, void (*typing)(Buffer *), Replacement edit, ExtRange *range) {
    Buffer *buf = buf_new(1, S("one two three"));
    BufferSnapshot read = buf_snapshot(buf);
    typing(buf);
    BufferSnapshot now = buf_snapshot(buf);
    u32 count;
    Replacement *edits = ext_rebase(arena, &read, &now, &edit, 1, &count);
    if (range) *range = ext_map_range(edits, count, ext_rebase_range(&read, &now, *range));
    for (u32 i = count; i-- > 0;) buf_edit(buf, edits[i].start, edits[i].end, edits[i].text);
    Str text = rope_to_str(buf_text(buf), arena);
    snapshot_free(&read);
    snapshot_free(&now);
    buf_free(buf);
    return text;
}

static void typing_none(Buffer *buf) {
    UNUSED(buf);
}
static void typing_before(Buffer *buf) {
    buf_edit(buf, 0, 0, S(">> "));
}
static void typing_at_the_ends(Buffer *buf) {
    buf_edit(buf, 7, 7, S("]"));
    buf_edit(buf, 4, 4, S("["));
}
static void typing_deletes_it(Buffer *buf) {
    buf_edit(buf, 2, 9, S(""));
}
static void typing_deletes_half(Buffer *buf) {
    buf_edit(buf, 5, 10, S(""));
}
static void typing_inside(Buffer *buf) {
    buf_edit(buf, 5, 5, S("--"));
    buf_edit(buf, 8, 8, S("+"));
}
static void typing_replaces_the_inside(Buffer *buf) {
    buf_edit(buf, 5, 6, S("W"));
}

TEST(ext_rebase_carries_edits_to_the_text_as_it_is) {
    Arena *arena = arena_new(0);
    Replacement two = {4, 7, S("2")};
    ExtRange r = {4, 7};
    CHECK_STR(rebased(arena, typing_none, two, &r), S("one 2 three"));
    CHECK_EQ(r.start, 4);
    CHECK_EQ(r.end, 5);
    r = (ExtRange){4, 7};
    CHECK_STR(rebased(arena, typing_before, two, &r), S(">> one 2 three"));
    CHECK_EQ(r.start, 7);
    CHECK_EQ(r.end, 8);
    // What was typed at its ends stays: after the new text, as a later operation's would be.
    CHECK_STR(rebased(arena, typing_at_the_ends, two, NULL), S("one 2[] three"));
    // What was typed inside it is not the run's to replace: it stays, after the new text.
    r = (ExtRange){4, 7};
    CHECK_STR(rebased(arena, typing_inside, two, &r), S("one 2--+ three"));
    CHECK_EQ(r.start, 4);
    CHECK_EQ(r.end, 8);
    // Typed over a part of it, in as many bytes: still not the text the run read.
    CHECK_STR(rebased(arena, typing_replaces_the_inside, two, NULL), S("one 2W three"));
    // The text was deleted meanwhile: the edit is an insertion at the place that is left.
    CHECK_STR(rebased(arena, typing_deletes_it, two, NULL), S("on2hree"));
    CHECK_STR(rebased(arena, typing_deletes_half, two, NULL), S("one 2ree"));
    // An insertion stays after the text it followed.
    Replacement comma = {3, 3, S(",")};
    CHECK_STR(rebased(arena, typing_before, comma, NULL), S(">> one, two three"));
    CHECK_STR(rebased(arena, typing_deletes_it, comma, NULL), S("on,hree"));
    arena_free(arena);
}

TEST(extension_manifest_api_and_settings) {
    char error[300];
    Extension *ext = extension_parse(S("{\"id\": \"a\"}"), error, sizeof error);
    CHECK(ext && ext->api == 1 && ext->setting_count == 0);
    extension_free(ext);
    ext = extension_parse(S("{\"id\": \"a\", \"api\": 2, \"settings\": {"
                            "\"notes_folder\": {\"type\": \"string\", \"default\": \"notes\","
                            " \"description\": \"Where notes go.\"} } }"),
                          error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext && ext->api == 2 && ext->setting_count == 1);
    if (ext) CHECK_STR(ext->settings[0].description, S("Where notes go."));
    extension_free(ext);
    const char *refused[] = {
        "{\"id\": \"a\", \"api\": 3}",
        "{\"id\": \"a\", \"api\": 0}",
        "{\"id\": \"a\", \"api\": 1.5}",
        "{\"id\": \"a\", \"api\": \"2\"}",
        "{\"id\": \"a\", \"settings\": []}",
        "{\"id\": \"a\", \"settings\": {\"Bad Key\": {\"type\": \"string\", \"default\": \"\"}}}",
        "{\"id\": \"a\", \"settings\": {\"9k\": {\"type\": \"string\", \"default\": \"\"}}}",
        "{\"id\": \"a\", \"settings\": {\"k\": {\"type\": \"list\", \"default\": \"\"}}}",
        "{\"id\": \"a\", \"settings\": {\"k\": {\"type\": \"number\", \"default\": \"1\"}}}",
        "{\"id\": \"a\", \"settings\": {\"k\": {\"type\": \"string\"}}}",
        "{\"id\": \"a\", \"settings\": {\"k\": {\"default\": \"x\"}}}",
        "{\"id\": \"a\", \"settings\": {\"k\": {\"type\": \"string\", \"default\": \"a\\nb\"}}}",
        ("{\"id\": \"a\", \"settings\": {\"k\": {\"type\": \"string\", \"default\": \"\"},"
         " \"k\": {\"type\": \"string\", \"default\": \"\"}}}"),
    };
    for (u32 i = 0; i < ARRAY_LEN(refused); i++) {
        ext = extension_parse(str_from_cstr(refused[i]), error, sizeof error);
        if (ext || !error[0]) test_fail(__FILE__, __LINE__, "accepted: %s", refused[i]);
        extension_free(ext);
    }
}

// A module may only import what its manifest's API version has.
TEST(extension_api_version_gates_the_imports) {
    Call calls[] = {ASK("doc_active", 0)};
    const char *v1 = "{ \"id\": \"script\", \"module\": \"m.wasm\","
                     " \"commands\": [ {\"id\": \"cmd\", \"title\": \"Cmd\"} ] }";
    WasmBuild b = {0};
    u32 none = wb_type(&b, "", "");
    u32 active = wb_import(&b, "wye", "doc_active", wb_type(&b, "", "i"));
    u8 code[] = {0x10, (u8)active, 0x1A, 0x0B};
    wb_export(&b, "cmd", 0, wb_func(&b, none, "", code, sizeof code));
    ByteBuf bytes = wb_finish(&b);
    char dir[64], error[300];
    temp_dir(dir, sizeof dir);
    write_at(dir, "extension.json", str_from_cstr(v1));
    write_at(dir, "m.wasm", (Str){(const char *)bytes.items, bytes.len});
    array_free(&bytes);
    CHECK(extension_load(dir, error, sizeof error) == NULL);
    CHECK(strstr(error, "wye.doc_active") != NULL);
    remove_all(dir);
    // The same call with "api": 2 loads.
    Extension *ext = script_extension(calls, 1, S(""), NULL);
    CHECK(ext != NULL);
    extension_free(ext);
}

TEST(ext_state_file) {
    Arena *arena = arena_new(0);
    u32 count;
    // Nothing yet, then two keys, one changed and one removed, a key with a quote.
    Str file = ext_state_apply(arena, S(""), NULL, 0);
    CHECK_STR(file, S("{}"));
    ExtStateEntry first[] = {{S("count"), S("1")}, {S("na\"me"), S("two\nlines \\ \xC3\xA9")}};
    file = ext_state_apply(arena, file, first, 2);
    ExtStateEntry *e = ext_state_parse(arena, file, &count);
    CHECK_EQ(count, 2);
    if (count == 2) {
        CHECK_STR(e[0].key, S("count"));
        CHECK_STR(e[1].key, S("na\"me"));
        CHECK_STR(e[1].value, S("two\nlines \\ \xC3\xA9"));
    }
    ExtStateEntry second[] = {{S("count"), S("2")}, {S("na\"me"), S("")}, {S("gone"), S("")}};
    file = ext_state_apply(arena, file, second, 3);
    e = ext_state_parse(arena, file, &count);
    CHECK_EQ(count, 1);
    if (count == 1) CHECK_STR(e[0].value, S("2"));
    // A file that is not what wye_state_set writes is no state, and is written over.
    const char *refused[] = {"",
                             "[]",
                             "{\"a\": 1}",
                             "{\"a\": \"\"}",
                             "{\"\": \"v\"}",
                             "{\"a\": \"1\", \"a\": \"2\"}",
                             "{\"two\\nlines\": \"v\"}",
                             "{"};
    for (u32 i = 0; i < ARRAY_LEN(refused); i++) {
        CHECK(ext_state_parse(arena, str_from_cstr(refused[i]), &count) == NULL);
        CHECK_EQ(count, 0);
    }
    file = ext_state_apply(arena, S("not json"), first, 1);
    e = ext_state_parse(arena, file, &count);
    CHECK_EQ(count, 1);
    // A key longer than a key may be, and more state than an extension may keep.
    char *big = arena_push(arena, EXT_MAX_STATE_VALUE + 1, 1);
    memset(big, 'x', EXT_MAX_STATE_VALUE + 1);
    ExtStateEntry long_key[] = {{{big, EXT_MAX_STATE_KEY + 1}, S("v")}};
    CHECK(ext_state_parse(arena, ext_state_apply(arena, S(""), long_key, 1), &count) == NULL);
    ExtStateEntry long_value[] = {{S("k"), {big, EXT_MAX_STATE_VALUE + 1}}};
    CHECK(ext_state_parse(arena, ext_state_apply(arena, S(""), long_value, 1), &count) == NULL);
    long_value[0].value.len = EXT_MAX_STATE_VALUE;
    CHECK(ext_state_parse(arena, ext_state_apply(arena, S(""), long_value, 1), &count) != NULL);
    ExtStateEntry many[20];
    char keys[20][4];
    for (u32 i = 0; i < 20; i++) {
        snprintf(keys[i], sizeof keys[i], "k%u", i);
        many[i] = (ExtStateEntry){str_from_cstr(keys[i]), {big, EXT_MAX_STATE_VALUE}};
    }
    CHECK(ext_state_parse(arena, ext_state_apply(arena, S(""), many, 15), &count) != NULL);
    CHECK(ext_state_parse(arena, ext_state_apply(arena, S(""), many, 17), &count) == NULL);
    arena_free(arena);
}

// The extension of the documentation, compiled from extensions/tidy/tidy.c: a prompt and a
// new file, a picker over the project's files, and the handler that runs before a save.
TEST(extension_tidy) {
    char error[300];
    Extension *ext = extension_load(WYE_SOURCE_DIR "/extensions/tidy", error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    if (!ext) return;
    CHECK_EQ(ext->api, 2);
    CHECK_EQ(ext->setting_count, 1);

    // New Note: asks for a title, creates notes/<title>.md, a heading, the cursor after it.
    Driver d = {.answers = {{.text = S("Ideas")}, {.value = 1}}, .answer_count = 2};
    ExtRun *run = ext_run_new(ext, S("new_note"), S("New Note"), NULL, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &d), EXT_STEP_DONE);
    CHECK_EQ(d.kinds[0], EXT_ASK_PROMPT);
    CHECK_STR(str_from_cstr(d.texts[0]), S("Note title"));
    CHECK_EQ(d.kinds[1], EXT_ASK_CREATE);
    CHECK_STR(str_from_cstr(d.texts[1]), S("notes/Ideas.md"));
    const ExtEffects *e = ext_run_effects(run);
    CHECK_EQ(e->doc_count, 1);
    if (e->doc_count == 1) {
        const ExtDocEffects *note = &e->docs[0];
        CHECK_STR(note->path, S("notes/Ideas.md"));
        CHECK_EQ(note->edit_count, 1);
        CHECK_STR(note->edits[0].text, S("# Ideas\n\n"));
        CHECK(note->save && note->show == 1);
        ExtRange cursor = ext_map_range(note->edits, 1, note->selections[0]);
        CHECK_EQ(cursor.start, 9);
        CHECK_EQ(cursor.end, 9);
    }
    ext_run_free(run);
    // Closed without a title, or the note exists: nothing is made.
    Driver closed = {.answers = {{.cancelled = true}}, .answer_count = 1};
    run = ext_run_new(ext, S("new_note"), S("New Note"), NULL, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &closed), EXT_STEP_DONE);
    CHECK_EQ(closed.asked, 1);
    CHECK_EQ(ext_run_effects(run)->doc_count, 0);
    ext_run_free(run);
    Driver exists = {.answers = {{.text = S("Ideas")}, {.value = 0}}, .answer_count = 2};
    run = ext_run_new(ext, S("new_note"), S("New Note"), NULL, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &exists), EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(exists.message), S("That note already exists"));
    CHECK_EQ(ext_run_effects(run)->doc_count, 0);
    ext_run_free(run);
    // The folder is a setting.
    Arena *arena = arena_new(0);
    ExtRunInput with = {.settings = json_parse(arena, S("{\"notes_folder\": \"doc\"}"), NULL)};
    Driver set = {.answers = {{.text = S("A")}, {.value = 1}}, .answer_count = 2};
    run = ext_run_new(ext, S("new_note"), S("New Note"), &with, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &set), EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(set.texts[1]), S("doc/A.md"));
    ext_run_free(run);
    arena_free(arena);

    // Go to TODO: the C files listed, each opened, the TODOs in a picker, the chosen one
    // selected and shown.
    ExtDocInput a = doc_input(21, "int a; // TODO one\n", "a.c", NULL, 0);
    ExtDocInput b = doc_input(22, "x\n  /* TODO two */\nTODO three", "src/b.c", NULL, 0);
    Driver todo = {.answers = {{.text = S("a.c\nsrc/b.c")}, {.doc = &a}, {.doc = &b}, {.value = 1}},
                   .answer_count = 4};
    run = ext_run_new(ext, S("go_to_todo"), S("Go to TODO"), NULL, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &todo), EXT_STEP_DONE);
    CHECK_EQ(todo.kinds[0], EXT_ASK_FILES);
    CHECK_STR(str_from_cstr(todo.texts[0]), S("**/*.c"));
    CHECK_EQ(todo.kinds[3], EXT_ASK_PICK);
    CHECK_STR(str_from_cstr(todo.details[3]),
              S("a.c: int a; // TODO one\nsrc/b.c: /* TODO two */\nsrc/b.c: TODO three"));
    e = ext_run_effects(run);
    CHECK_EQ(e->doc_count, 1);
    if (e->doc_count == 1) {
        CHECK_EQ(e->docs[0].id, 22);
        CHECK_EQ(e->docs[0].selections[0].start, 7);
        CHECK_EQ(e->docs[0].selections[0].end, 11);
        CHECK_EQ(e->docs[0].show, 1);
        CHECK_EQ(e->docs[0].edit_count, 0);
    }
    ext_run_free(run);
    Driver none = {.answers = {{.text = S("")}}, .answer_count = 1};
    run = ext_run_new(ext, S("go_to_todo"), S("Go to TODO"), NULL, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &none), EXT_STEP_DONE);
    CHECK_STR(str_from_cstr(none.message), S("No TODO"));
    ext_run_free(run);

    // Before a save: blanks at the end of lines go, those inside them stay.
    ExtDocInput doc = doc_input(31, "a  \n\tb c\t \n\n  \nlast ", "x.txt", NULL, 0);
    ExtRunInput saving = {.docs = &doc, .doc_count = 1, .event = 1};
    Driver quiet = {0};
    run = ext_run_new(ext, S("strip_trailing"), S("Tidy"), &saving, NULL, error, sizeof error);
    CHECK_EQ(drive(run, &quiet), EXT_STEP_DONE);
    e = ext_run_effects(run);
    CHECK_EQ(e->doc_count, 1);
    if (e->doc_count == 1) {
        Arena *scratch = arena_new(0);
        Buffer *buf = buf_new(1, S("a  \n\tb c\t \n\n  \nlast "));
        for (u32 i = e->docs[0].edit_count; i-- > 0;)
            buf_edit(buf, e->docs[0].edits[i].start, e->docs[0].edits[i].end, S(""));
        CHECK_STR(rope_to_str(buf_text(buf), scratch), S("a\n\tb c\n\n\nlast"));
        buf_free(buf);
        arena_free(scratch);
    }
    ext_run_free(run);
    extension_free(ext);
}

// The application tests install copies of the extensions built here: a copy that was not
// taken again after a rebuild would test an old module.
TEST(extension_fixture_copies_are_current) {
    const char *pairs[][2] = {
        {"extensions/tidy/tidy.wasm", "tests/app/fixtures/scripting/ext/tidy/tidy.wasm"},
        {"extensions/tidy/extension.json", "tests/app/fixtures/scripting/ext/tidy/extension.json"},
        {"tests/data/probe-extension/probe.wasm",
         "tests/app/fixtures/scripting/ext/probe/probe.wasm"},
        {"tests/data/probe-extension/extension.json",
         "tests/app/fixtures/scripting/ext/probe/extension.json"},
        {"tests/data/reach-extension/reach.wasm",
         "tests/app/fixtures/scripting/ext/reach/reach.wasm"},
        {"tests/data/reach-extension/extension.json",
         "tests/app/fixtures/scripting/ext/reach/extension.json"},
        {"tests/data/watch-extension/watch.wasm",
         "tests/app/fixtures/scripting/ext/watch/watch.wasm"},
        {"tests/data/watch-extension/extension.json",
         "tests/app/fixtures/scripting/ext/watch/extension.json"},
    };
    Arena *arena = arena_new(0);
    for (u32 i = 0; i < ARRAY_LEN(pairs); i++) {
        Str built = {0}, copy = {0};
        CHECK(os_read_file(
            arena, str_cstr(arena, str_fmt(arena, WYE_SOURCE_DIR "/%s", pairs[i][0])), &built));
        CHECK(os_read_file(
            arena, str_cstr(arena, str_fmt(arena, WYE_SOURCE_DIR "/%s", pairs[i][1])), &copy));
        if (!str_eq(built, copy))
            test_fail(__FILE__, __LINE__, "%s is not %s", pairs[i][1], pairs[i][0]);
    }
    char error[300];
    Extension *probe =
        extension_load(WYE_SOURCE_DIR "/tests/data/probe-extension", error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    extension_free(probe);
    arena_free(arena);
}

TEST(extension_manifest_events) {
    char error[300];
    Extension *ext = extension_parse(
        S("{\"id\": \"a\", \"api\": 2, \"module\": \"m.wasm\", \"events\": ["
          "{\"on\": \"will-save\", \"function\": \"strip\", \"languages\": [\"c\", \"markdown\"]},"
          "{\"on\": \"open\", \"function\": \"on_open\", \"paths\": [\"**/*.todo\", \"notes/**\"]},"
          "{\"on\": \"project-open\", \"function\": \"ready\"} ] }"),
        error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext && ext->event_count == 3);
    if (ext && ext->event_count == 3) {
        const ExtEvent *save = &ext->events[0], *open = &ext->events[1];
        CHECK_EQ(save->on, EXT_ON_WILL_SAVE);
        CHECK_STR(save->function, S("strip"));
        CHECK_EQ(ext->events[2].on, EXT_ON_PROJECT_OPEN);
        // A list of languages takes its languages, wherever the file is.
        CHECK(ext_event_matches(save, S("c"), S("src/a.c")));
        CHECK(ext_event_matches(save, S("markdown"), S("")));
        CHECK(!ext_event_matches(save, S("rust"), S("src/a.rs")));
        CHECK(!ext_event_matches(save, S(""), S("a")));
        // A list of globs takes the paths one of them matches, inside the project.
        CHECK(ext_event_matches(open, S("c"), S("deep/er/x.todo")));
        CHECK(ext_event_matches(open, S(""), S("notes/a.md")));
        CHECK(!ext_event_matches(open, S(""), S("src/a.md")));
        CHECK(!ext_event_matches(open, S(""), S("")));
        // No filter takes everything.
        CHECK(ext_event_matches(&ext->events[2], S(""), S("")));
    }
    extension_free(ext);
    // Both filters must pass.
    ext = extension_parse(S("{\"id\": \"a\", \"api\": 2, \"module\": \"m.wasm\", \"events\": ["
                            "{\"on\": \"save\", \"function\": \"f\", \"languages\": [\"c\"],"
                            " \"paths\": [\"src/**\"]} ] }"),
                          error, sizeof error);
    CHECK(ext && ext->event_count == 1);
    if (ext && ext->event_count == 1) {
        CHECK(ext_event_matches(&ext->events[0], S("c"), S("src/a.c")));
        CHECK(!ext_event_matches(&ext->events[0], S("c"), S("lib/a.c")));
        CHECK(!ext_event_matches(&ext->events[0], S("go"), S("src/a.go")));
    }
    extension_free(ext);
#define EVENTS(text) "{\"id\": \"a\", \"api\": 2, \"module\": \"m.wasm\", \"events\": " text "}"
    const char *refused[] = {
        EVENTS("{}"),
        EVENTS("[{\"function\": \"f\"}]"),
        EVENTS("[{\"on\": \"save\"}]"),
        EVENTS("[{\"on\": \"saved\", \"function\": \"f\"}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"\"}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"not a name\"}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"languages\": \"c\"}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"languages\": [\"C++\"]}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"paths\": [\"\"]}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"paths\": [\"a,b\"]}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"paths\": [\"!a\"]}]"),
        EVENTS("[{\"on\": \"save\", \"function\": \"f\", \"paths\": [\"/etc/*\"]}]"),
        EVENTS("[{\"on\": \"project-open\", \"function\": \"f\", \"paths\": [\"a\"]}]"),
        EVENTS("[{\"on\": \"project-open\", \"function\": \"f\", \"languages\": [\"c\"]}]"),
        // Events are part of version 2, and are functions of a module.
        ("{\"id\": \"a\", \"module\": \"m.wasm\","
         " \"events\": [{\"on\": \"save\", \"function\": \"f\"}]}"),
        "{\"id\": \"a\", \"api\": 2, \"events\": [{\"on\": \"save\", \"function\": \"f\"}]}",
    };
#undef EVENTS
    for (u32 i = 0; i < ARRAY_LEN(refused); i++) {
        ext = extension_parse(str_from_cstr(refused[i]), error, sizeof error);
        if (ext || !error[0]) test_fail(__FILE__, __LINE__, "accepted: %s", refused[i]);
        extension_free(ext);
    }
    for (u32 k = 0; k < EXT_EVENT_KINDS; k++) CHECK(ext_event_name((ExtEventKind)k)[0] != 0);
    CHECK_STR(str_from_cstr(ext_event_name(EXT_ON_WILL_SAVE)), S("will-save"));
    CHECK_STR(str_from_cstr(ext_event_name(EXT_EVENT_KINDS)), S(""));
}

// What the table of events says a handler may not do comes back as a call that failed.
TEST(ext_run_refuses_what_its_event_does_not_allow) {
    CHECK_EQ(ext_event_refuses(EXT_ON_OPEN), EXT_NO_ACTIONS);
    CHECK_EQ(ext_event_refuses(EXT_ON_CHANGE), EXT_NO_ACTIONS);
    CHECK_EQ(ext_event_refuses(EXT_ON_PROJECT_OPEN), EXT_NO_EDITS | EXT_NO_SAVES | EXT_NO_ACTIONS);
    CHECK_EQ(ext_event_refuses(EXT_ON_CLOSE), EXT_NO_EDITS | EXT_NO_SAVES | EXT_NO_ACTIONS);
    CHECK_EQ(ext_event_refuses(EXT_ON_WILL_SAVE), EXT_NO_ASKING | EXT_NO_SAVES | EXT_NO_ACTIONS);
    CHECK_EQ(ext_event_refuses(EXT_ON_SAVE), EXT_NO_SAVES | EXT_NO_ACTIONS);
    const u8 data[] = {'n', '.', 'm', 'd'};
    struct {
        u32 refuses;
        i32 replace, create, save, confirm;
    } cases[] = {
        {0, 1, 1, 1, 1},
        {EXT_NO_EDITS, 0, 0, 1, 1},
        {EXT_NO_SAVES, 1, 1, 0, 1},
        {EXT_NO_ASKING, 1, 1, 1, EXT_CANCELLED},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        ExtDocInput docs[] = {doc_input(7, "one", "a.md", NULL, 0)};
        ExtRunInput input = {
            .docs = docs, .doc_count = 1, .active = 1, .event = 1, .refuses = cases[i].refuses};
        Call calls[] = {
            ASK("doc_event", 1),
            ASK("doc_replace", cases[i].replace, 1, 0, 3, DATA_AT, 1),
            ASK("doc_create", cases[i].create ? 2 : 0, DATA_AT, 4),
            ASK("doc_save", cases[i].save, 1),
            ASK("confirm", cases[i].confirm, DATA_AT, 1),
        };
        Extension *ext =
            script_extension(calls, ARRAY_LEN(calls), (Str){(const char *)data, sizeof data}, NULL);
        Driver d = {.answers = {{.value = 1}, {.value = 1}}, .answer_count = 2};
        ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
        // A question that is refused never reaches the person.
        if (run) CHECK_EQ(d.asked, (u32)(cases[i].create != 0) + (cases[i].confirm == 1));
        ext_run_free(run);
        extension_free(ext);
    }
}

// Every wait gives the run its fuel back, so their number has an end: past it a call that
// would wait fails instead.
TEST(ext_run_waits_a_bounded_number_of_times) {
    enum { CALLS = EXT_MAX_WAITS + 5 };
    Call *calls = calloc(CALLS, sizeof *calls);
    for (u32 i = 0; i < CALLS; i++) calls[i] = (Call)ASK("files", 0, 16, 1, 1000, 100);
    Extension *ext = script_extension(calls, CALLS, S("*"), NULL);
    Driver d = {0};
    ExtRun *run = script_run(ext, NULL, &d, EXT_STEP_DONE);
    CHECK_EQ(d.asked, EXT_MAX_WAITS);
    ext_run_free(run);
    extension_free(ext);
    free(calls);
}

#define PERMITS(text) "{\"id\": \"a\", \"api\": 2, \"permissions\": " text "}"

TEST(extension_manifest_permissions) {
    char error[300];
    Arena *arena = arena_new(0);
    Extension *ext = extension_parse(
        S(PERMITS("{\"exec\": [\"clang-format\", \"python3.12\", \"clang-format\"],"
                  " \"net\": [\"api.example.com\"],"
                  " \"actions\": [\"toggle-comment\", \"open-project:*\", \"theme:wye-dark\"]}")),
        error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(ext != NULL);
    if (ext) {
        // An entry written twice is there once.
        CHECK_EQ(ext->permissions.exec_count, 2);
        CHECK(ext_may_exec(ext, S("clang-format")) && ext_may_exec(ext, S("python3.12")));
        CHECK(!ext_may_exec(ext, S("clang")) && !ext_may_exec(ext, S("")));
        CHECK(!ext_may_exec(ext, S("/usr/bin/clang-format")));
        CHECK(!ext_may_exec(ext, S("clang-format ")) && !ext_may_exec(ext, S("Clang-Format")));

        CHECK(ext_may_reach(ext, S("https://api.example.com")));
        CHECK(ext_may_reach(ext, S("https://api.example.com/v1/x?y=1#z")));
        CHECK(ext_may_reach(ext, S("https://API.Example.COM:8443/")));
        CHECK(ext_may_reach(ext, S("https://api.example.com?q")));
        // Another scheme, another host, a host that only looks like it.
        CHECK(!ext_may_reach(ext, S("http://api.example.com/")));
        CHECK(!ext_may_reach(ext, S("api.example.com")));
        CHECK(!ext_may_reach(ext, S("https://example.com/")));
        CHECK(!ext_may_reach(ext, S("https://evil.api.example.com/")));
        CHECK(!ext_may_reach(ext, S("https://api.example.com.evil.org/")));
        CHECK(!ext_may_reach(ext, S("https://api.example.com@evil.org/")));
        CHECK(!ext_may_reach(ext, S("https://user:pw@api.example.com/")));
        CHECK(!ext_may_reach(ext, S("https://evil.org/api.example.com")));
        CHECK(!ext_may_reach(ext, S("https://api.example.com:80x/")));
        // Every digit is a port's, and capitals are the same host.
        CHECK(ext_may_reach(ext, S("https://api.example.com:9090/")));
        CHECK(ext_may_reach(ext, S("https://API.EXAMPLE.COM/")));
        CHECK(!ext_may_reach(ext, S("https://")) && !ext_may_reach(ext, S("")));

        CHECK(ext_may_act(ext, S("toggle-comment")));
        CHECK(ext_may_act(ext, S("open-project:/any/where")));
        CHECK(ext_may_act(ext, S("open-project:")));
        CHECK(ext_may_act(ext, S("theme:wye-dark")));
        // An argument is not listed by its action, nor an action by one of its arguments.
        CHECK(!ext_may_act(ext, S("theme:wye-light")));
        CHECK(!ext_may_act(ext, S("theme")));
        CHECK(!ext_may_act(ext, S("open-project")));
        CHECK(!ext_may_act(ext, S("toggle-comment:x")));
        CHECK(!ext_may_act(ext, S("open-projects:x")));
        CHECK(!ext_may_act(ext, S("save")));
        CHECK_STR(ext_permissions_text(arena, &ext->permissions),
                  S("run clang-format, python3.12; reach api.example.com; run the actions "
                    "toggle-comment, open-project:*, theme:wye-dark"));
    }
    extension_free(ext);
    ext = extension_parse(S(PERMITS("{\"actions\": [\"save\"]}")), error, sizeof error);
    CHECK(ext != NULL);
    if (ext) CHECK_STR(ext_permissions_text(arena, &ext->permissions), S("run the action save"));
    extension_free(ext);
    ext = extension_parse(S("{\"id\": \"a\"}"), error, sizeof error);
    if (ext) CHECK_STR(ext_permissions_text(arena, &ext->permissions), S(""));
    if (ext) CHECK(!ext_may_act(ext, S("save")) && !ext_may_reach(ext, S("https://a.org/")));
    extension_free(ext);

    const char *refused[] = {
        PERMITS("[]"),
        PERMITS("{\"files\": []}"),
        PERMITS("{\"exec\": \"tr\"}"),
        PERMITS("{\"exec\": [\"/bin/sh\"]}"),
        PERMITS("{\"exec\": [\"a b\"]}"),
        PERMITS("{\"exec\": [\"\"]}"),
        PERMITS("{\"exec\": [\"-rf\"]}"),
        PERMITS("{\"exec\": [\"..\"]}"),
        PERMITS("{\"exec\": [3]}"),
        PERMITS("{\"net\": [\"https://a.org\"]}"),
        PERMITS("{\"net\": [\"a.org/path\"]}"),
        PERMITS("{\"net\": [\"a.org:443\"]}"),
        PERMITS("{\"net\": [\"*.a.org\"]}"),
        PERMITS("{\"net\": [\"A.org\"]}"),
        PERMITS("{\"net\": [\".a.org\"]}"),
        PERMITS("{\"net\": [\"a..org\"]}"),
        PERMITS("{\"net\": [\"a.org.\"]}"),
        PERMITS("{\"actions\": [\"Save\"]}"),
        PERMITS("{\"actions\": [\"\"]}"),
        PERMITS("{\"actions\": [\"a\\nb\"]}"),
        // What no manifest may list.
        PERMITS("{\"actions\": [\"install-extension\"]}"),
        PERMITS("{\"actions\": [\"install-extension:/tmp/x\"]}"),
        PERMITS("{\"actions\": [\"install-extension:*\"]}"),
        PERMITS("{\"actions\": [\"remove-extension\"]}"),
        PERMITS("{\"actions\": [\"toggle-extension\"]}"),
        PERMITS("{\"actions\": [\"update-extension\"]}"),
        PERMITS("{\"actions\": [\"browse-extensions\"]}"),
        PERMITS("{\"actions\": [\"trust-folder\"]}"),
        PERMITS("{\"actions\": [\"agent-trust-folder\"]}"),
        PERMITS("{\"actions\": [\"agent-permission-mode\"]}"),
        PERMITS("{\"actions\": [\"ext:other.command\"]}"),
        // Permissions are part of version 2.
        "{\"id\": \"a\", \"permissions\": {\"exec\": [\"tr\"]}}",
    };
    for (u32 i = 0; i < ARRAY_LEN(refused); i++) {
        ext = extension_parse(str_from_cstr(refused[i]), error, sizeof error);
        if (ext || !error[0]) test_fail(__FILE__, __LINE__, "accepted: %s", refused[i]);
        extension_free(ext);
    }
    CHECK(ext_action_forbidden(S("install-extension-dev:/x")));
    CHECK(ext_action_forbidden(S("ext:a.b")));
    CHECK(!ext_action_forbidden(S("save")) && !ext_action_forbidden(S("open-project:trust")));
    // An empty object, and one in a version 1 manifest that asks for nothing, are fine.
    ext =
        extension_parse(S("{\"id\": \"a\", \"permissions\": {\"exec\": []}}"), error, sizeof error);
    CHECK(ext != NULL);
    extension_free(ext);
    arena_free(arena);
}

// An update asks again when it declares something the installed copy does not.
TEST(extension_update_that_asks_for_more) {
    char error[300];
    struct {
        const char *installed, *update;
        bool asks;
    } cases[] = {
        {NULL, "{\"id\": \"a\"}", false},
        {NULL, PERMITS("{\"exec\": [\"tr\"]}"), true},
        {NULL, PERMITS("{\"net\": [\"a.org\"]}"), true},
        {NULL, PERMITS("{\"actions\": [\"save\"]}"), true},
        {PERMITS("{\"exec\": [\"tr\"]}"), PERMITS("{\"exec\": [\"tr\"]}"), false},
        {PERMITS("{\"exec\": [\"tr\", \"wc\"]}"), PERMITS("{\"exec\": [\"wc\"]}"), false},
        {PERMITS("{\"exec\": [\"tr\"]}"), "{\"id\": \"a\"}", false},
        {PERMITS("{\"exec\": [\"tr\"]}"), PERMITS("{\"exec\": [\"tr\", \"wc\"]}"), true},
        {PERMITS("{\"exec\": [\"tr\"]}"), PERMITS("{\"net\": [\"tr\"]}"), true},
        {PERMITS("{\"net\": [\"a.org\"]}"), PERMITS("{\"net\": [\"b.org\"]}"), true},
        {PERMITS("{\"actions\": [\"theme:*\"]}"), PERMITS("{\"actions\": [\"theme:x\"]}"), false},
        {PERMITS("{\"actions\": [\"theme:x\"]}"), PERMITS("{\"actions\": [\"theme:*\"]}"), true},
        {PERMITS("{\"actions\": [\"save\"]}"), PERMITS("{\"actions\": [\"undo\"]}"), true},
        {"{\"id\": \"a\"}", PERMITS("{\"actions\": [\"save\"]}"), true},
        // Native code is asked about every time.
        {"{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"grammar\": \"q\"}]}",
         "{\"id\": \"a\", \"languages\": [{\"name\": \"q\", \"grammar\": \"q\"}]}", true},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        Extension *old = cases[i].installed ? extension_parse(str_from_cstr(cases[i].installed),
                                                              error, sizeof error)
                                            : NULL;
        Extension *new = extension_parse(str_from_cstr(cases[i].update), error, sizeof error);
        CHECK(new != NULL && (old != NULL) == (cases[i].installed != NULL));
        if (new && ext_asks_more(new, old) != cases[i].asks)
            test_fail(__FILE__, __LINE__, "case %u: %s after %s", i, cases[i].update,
                      cases[i].installed ? cases[i].installed : "nothing");
        extension_free(old);
        extension_free(new);
    }
}

// Installing an extension with permissions needs the caller's word, once: the same copy
// again, or one that asks for less, does not.
TEST(extension_install_asks_about_permissions) {
    char home[256], src[256], extensions[300], path[400], id[64], error[300];
    snprintf(home, sizeof home, "/tmp/wye-test-perm-%d", (int)getpid());
    snprintf(src, sizeof src, "%s/src", home);
    snprintf(extensions, sizeof extensions, "%s/extensions", home);
    remove_all(home);
    os_make_dir(home);
    os_make_dir(src);
    write_at(src, "extension.json", S(PERMITS("{\"exec\": [\"tr\"]}")));
    bool asks = false;
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &asks, error, sizeof error));
    CHECK(asks);
    CHECK(strstr(error, "permissions") != NULL);
    snprintf(path, sizeof path, "%s/a", extensions);
    CHECK(!os_file_info(path).exists);
    CHECK(extension_install(src, extensions, true, id, sizeof id, &asks, error, sizeof error));
    CHECK(os_file_info(path).exists);
    // The same again: nothing to ask; it only is installed already.
    asks = true;
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &asks, error, sizeof error));
    CHECK(!asks);
    CHECK(strstr(error, "installed already") != NULL);
    // More than what is installed asks again.
    write_at(src, "extension.json", S(PERMITS("{\"exec\": [\"tr\"], \"net\": [\"a.org\"]}")));
    CHECK(!extension_install(src, extensions, false, id, sizeof id, &asks, error, sizeof error));
    CHECK(asks);
    remove_all(src);
    remove_all(home);
}

// The three functions that leave the project are checked against the manifest before the
// run asks for anything, and say in the log what they refused.
TEST(ext_run_checks_permissions) {
    const char *manifest = "{ \"id\": \"script\", \"api\": 2, \"module\": \"m.wasm\","
                           " \"commands\": [ {\"id\": \"cmd\", \"title\": \"Cmd\"} ],"
                           " \"permissions\": { \"exec\": [\"tr\"], \"net\": [\"a.org\"],"
                           " \"actions\": [\"save\", \"theme:*\"] } }";
    // 16 "save" 20 "undo" 24 "theme:dusk" 34 "tr\na-z" 40 "ls" 42 "GET" 45 "https://a.org/x"
    // 60 "https://b.org/" 74 "in" 76 "PUT" 79 "FTP" 82 "t\0r"
    Str data = S("saveundotheme:dusktr\na-zlsGEThttps://a.org/xhttps://b.org/inPUTFTPt\0r");
    Call calls[] = {
        ASK("action", 1, 16, 4),
        ASK("action", 0, 20, 4),
        ASK("action", 1, 24, 10),
        ASK("action", 0, 16, 0),
        // A program: its status comes back, its output at 1000 and the length at 2000.
        ASK("exec", 7, 34, 6, 74, 2, 1000, 100, 2000),
        SAY("output", 1000, 3),
        SAY("output", 2000, 1),
        ASK("exec", EXT_DENIED, 40, 2, 74, 0, 1000, 100, 2000),
        ASK("exec", EXT_FAILED, 34, 0, 74, 0, 1000, 100, 2000),
        ASK("exec", EXT_FAILED, 82, 3, 74, 0, 1000, 100, 2000),
        // The host could not start it.
        ASK("exec", EXT_FAILED, 34, 6, 74, 0, 1000, 100, 2000),
        ASK("http", 200, 42, 3, 45, 15, 74, 2, 1000, 100, 2000),
        SAY("output", 1000, 4),
        ASK("http", EXT_DENIED, 42, 3, 60, 14, 74, 0, 1000, 100, 2000),
        ASK("http", EXT_FAILED, 79, 3, 45, 15, 74, 0, 1000, 100, 2000),
        ASK("http", 404, 76, 3, 45, 15, 74, 0, 1000, 100, 2000),
    };
    Extension *ext = script_extension(calls, ARRAY_LEN(calls), data, manifest);
    ExtRunInput input = {.trusted = true};
    Driver d = {.answers = {{.value = 7, .text = S("OUT")},
                            {.cancelled = true},
                            {.value = 200, .text = S("body")},
                            {.value = 404}},
                .answer_count = 4};
    ExtRun *run = script_run(ext, &input, &d, EXT_STEP_DONE);
    CHECK_EQ(d.asked, 4);
    CHECK_EQ(d.kinds[0], EXT_ASK_EXEC);
    CHECK_STR(str_from_cstr(d.texts[0]), S("tr\na-z"));
    CHECK_STR(str_from_cstr(d.details[0]), S("in"));
    CHECK_EQ(d.kinds[2], EXT_ASK_HTTP);
    CHECK_STR(str_from_cstr(d.texts[2]), S("GET https://a.org/x"));
    CHECK_STR(str_from_cstr(d.texts[3]), S("PUT https://a.org/x"));
    // The output, its length (the byte 3, which the Output tab shows as a blank), the body.
    CHECK_STR(str_from_cstr(d.output), S("OUT body"));
    CHECK(strstr(d.log, "action undo: the manifest's permissions do not list it") != NULL);
    CHECK(strstr(d.log, "program ls: the manifest's permissions do not list it") != NULL);
    CHECK(strstr(d.log, "request to https://b.org/: the manifest's permissions") != NULL);
    if (run) {
        const ExtEffects *e = ext_run_effects(run);
        CHECK_EQ(e->action_count, 2);
        if (e->action_count == 2) {
            CHECK_STR(e->actions[0], S("save"));
            CHECK_STR(e->actions[1], S("theme:dusk"));
        }
    }
    ext_run_free(run);

    // In a folder that is not trusted nothing is run or fetched; actions stay.
    Call untrusted[] = {
        ASK("exec", EXT_DENIED, 34, 6, 74, 0, 1000, 100, 2000),
        ASK("http", EXT_DENIED, 42, 3, 45, 15, 74, 0, 1000, 100, 2000),
        ASK("action", 1, 16, 4),
    };
    extension_free(ext);
    ext = script_extension(untrusted, ARRAY_LEN(untrusted), data, manifest);
    Driver d2 = {0};
    run = script_run(ext, NULL, &d2, EXT_STEP_DONE);
    CHECK_EQ(d2.asked, 0);
    CHECK(strstr(d2.log, "program tr: the folder is not trusted") != NULL);
    CHECK(strstr(d2.log, "the folder is not trusted") != NULL);
    ext_run_free(run);

    // The handler of an event runs no action.
    Call handler[] = {ASK("action", 0, 16, 4)};
    extension_free(ext);
    ext = script_extension(handler, 1, data, manifest);
    ExtRunInput event = {.refuses = ext_event_refuses(EXT_ON_CHANGE), .trusted = true};
    Driver d3 = {0};
    run = script_run(ext, &event, &d3, EXT_STEP_DONE);
    CHECK(strstr(d3.log, "the handler of an event runs no actions") != NULL);
    if (run) CHECK_EQ(ext_run_effects(run)->action_count, 0);
    ext_run_free(run);
    extension_free(ext);
}
#undef PERMITS

// --- wye-ext ----------------------------------------------------------------------------

typedef struct ToolResult {
    int status;
    char out[8192], err[2048];
} ToolResult;

static ToolResult tool(const char *const *args) {
    ToolResult r = {0};
    char *argv[24] = {"wye-ext"};
    int argc = 1;
    for (; args[argc - 1] && argc < 23; argc++) argv[argc] = (char *)args[argc - 1];
    ByteBuf out = {0}, err = {0};
    r.status = ext_tool(argc, argv, &out, &err);
    snprintf(r.out, sizeof r.out, "%.*s", (int)out.len, (const char *)out.items);
    snprintf(r.err, sizeof r.err, "%.*s", (int)err.len, (const char *)err.items);
    array_free(&out);
    array_free(&err);
    return r;
}

#define TOOL(...) tool((const char *const[]){__VA_ARGS__, NULL})
#define TIDY WYE_SOURCE_DIR "/extensions/tidy"

// Tidy's own tests, as extensions/tidy/test.sh runs them: what a run prints is the file kept
// beside its input.
TEST(ext_tool_runs_tidy) {
    Arena *arena = arena_new(0);
    struct {
        const char *expected;
        ToolResult got;
    } cases[] = {
        {"trailing.expected",
         TOOL("run", TIDY, "strip_trailing", "--event", "will-save", "--project", TIDY "/tests",
              "--file", TIDY "/tests/trailing.txt")},
        {"note.expected", TOOL("run", TIDY, "new-note", "--project", TIDY "/tests", "--answers",
                               TIDY "/tests/note.answers")},
        {"todo.expected", TOOL("run", TIDY, "go-to-todo", "--project", TIDY "/tests", "--answers",
                               TIDY "/tests/todo.answers")},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        Str want = {0};
        CHECK(os_read_file(
            arena, str_cstr(arena, str_fmt(arena, TIDY "/tests/%s", cases[i].expected)), &want));
        CHECK_EQ(cases[i].got.status, 0);
        CHECK_STR(str_from_cstr(cases[i].got.err), S(""));
        CHECK_STR(str_from_cstr(cases[i].got.out), want);
    }
    arena_free(arena);
}

TEST(ext_tool_run_answers_and_options) {
    // A prompt closed: the command gives up, and nothing is to be changed.
    ToolResult r = TOOL("run", TIDY, "new-note", "--project", TIDY "/tests");
    CHECK_EQ(r.status, 0);
    CHECK_STR(str_from_cstr(r.out), S("prompt: Note title -> (closed)\n"));
    // A setting given on the command line is what wye_setting reads.
    r = TOOL("run", TIDY, "new-note", "--project", TIDY "/tests", "--answers",
             TIDY "/tests/note.answers", "--setting", "notes_folder=journal");
    CHECK(strstr(r.out, "file journal/Plans for June.md (new) (saved) (shown):") != NULL);
    // A picker answered by an item's text; an answer that is no item closes it.
    char answers[256], project[256];
    snprintf(project, sizeof project, "/tmp/wye-test-tool-%d", (int)getpid());
    remove_all(project);
    os_make_dir(project);
    snprintf(answers, sizeof answers, "%s/answers", project);
    os_write_file(answers, S("src/x.c: int a; // TODO first\n"));
    r = TOOL("run", TIDY, "go-to-todo", "--project", TIDY "/tests", "--answers", answers);
    CHECK(strstr(r.out, "selection src/x.c: 10-14") != NULL);
    os_write_file(answers, S("nothing like it\n"));
    r = TOOL("run", TIDY, "go-to-todo", "--project", TIDY "/tests", "--answers", answers);
    CHECK_EQ(r.status, 0);
    CHECK(strstr(r.err, "is not an item of the picker") != NULL);
    CHECK(strstr(r.out, "selection") == NULL);
    // A project with no C file has nothing to list.
    r = TOOL("run", TIDY, "go-to-todo", "--project", project);
    CHECK_STR(str_from_cstr(r.out), S("message: No TODO\n"));
    // What cannot be run says why, and fails.
    r = TOOL("run", TIDY, "no_such_function");
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "no such function") != NULL);
    r = TOOL("run", TIDY, "strip_trailing", "--event", "saved");
    CHECK_EQ(r.status, 2);
    r = TOOL("run", TIDY, "strip_trailing", "--file", "/no/such/file");
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "cannot read /no/such/file") != NULL);
    r = TOOL("run", "/no/such/extension", "x");
    CHECK_EQ(r.status, 1);
    // A program is not run from here: the call is denied, and the run goes on.
    r = TOOL("run", WYE_SOURCE_DIR "/tests/data/reach-extension", "list");
    CHECK_EQ(r.status, 0);
    CHECK(strstr(r.out, "message: ls denied") != NULL);
    r = TOOL("run", WYE_SOURCE_DIR "/tests/data/reach-extension", "select-everything");
    CHECK(strstr(r.out, "action: select-all") != NULL);
    // The handler of an event is refused what its event does not allow.
    r = TOOL("run", WYE_SOURCE_DIR "/tests/data/watch-extension", "on_will_save", "--event",
             "will-save", "--project", WYE_SOURCE_DIR "/tests/app/fixtures/scripting", "--file",
             WYE_SOURCE_DIR "/tests/app/fixtures/scripting/stamp.txt");
    CHECK_STR(str_from_cstr(r.out),
              S("output: will-save stamp.txt\nfile stamp.txt:\nfirst\nstamped\n"));
    remove_all(project);
}

TEST(ext_tool_new_check_and_pack) {
    char home[256], dir[300], path[400];
    snprintf(home, sizeof home, "/tmp/wye-test-new-%d", (int)getpid());
    snprintf(dir, sizeof dir, "%s/My Notes", home);
    remove_all(home);
    os_make_dir(home);
    ToolResult r = TOOL("new", dir);
    CHECK_EQ(r.status, 0);
    CHECK(strstr(r.out, "my-notes.c") != NULL);
    // What it wrote is a manifest that parses, with the id the folder's name gives, and the
    // SDK header as the repository has it.
    Arena *arena = arena_new(0);
    Str manifest = {0}, header = {0}, sdk = {0};
    snprintf(path, sizeof path, "%s/extension.json", dir);
    CHECK(os_read_file(arena, path, &manifest));
    char error[300];
    Extension *ext = extension_parse(manifest, error, sizeof error);
    CHECK_STR(str_from_cstr(error), S(""));
    if (ext) {
        CHECK_STR(ext->id, S("my-notes"));
        CHECK_STR(ext->module_path, S("my-notes.wasm"));
        CHECK_EQ(ext->api, EXT_API_VERSION);
        CHECK_EQ(ext->command_count, 1);
    }
    extension_free(ext);
    snprintf(path, sizeof path, "%s/wye.h", dir);
    CHECK(os_read_file(arena, path, &header));
    CHECK(os_read_file(arena, WYE_SOURCE_DIR "/extensions/wye.h", &sdk));
    CHECK_STR(header, sdk);
    snprintf(path, sizeof path, "%s/build.sh", dir);
    CHECK(os_file_info(path).exists);
    snprintf(path, sizeof path, "%s/my-notes.c", dir);
    CHECK(os_file_info(path).exists);
    // Not built yet: check says what is missing. Made twice: refused.
    r = TOOL("check", dir);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "there is no my-notes.wasm") != NULL);
    r = TOOL("new", dir);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "exists already") != NULL);
    snprintf(path, sizeof path, "%s/---", home);
    r = TOOL("new", path);
    CHECK_EQ(r.status, 1);

    r = TOOL("check", TIDY);
    CHECK_EQ(r.status, 0);
    CHECK_STR(str_from_cstr(r.out), S("ok: tidy 1.0.0, api 2, 2 commands, 1 event, 1 setting\n"));
    r = TOOL("check", WYE_SOURCE_DIR "/tests/data/reach-extension");
    CHECK(strstr(r.out, "permissions: run tr, touch; reach registry.example.invalid; run the "
                        "actions select-all, open-project:*\n") != NULL);

    // The archive unpacks to the extension, and the entry printed is one a registry takes.
    r = TOOL("pack", WYE_SOURCE_DIR "/tests/data/reach-extension", "--out", home);
    CHECK_EQ(r.status, 0);
    Str json_error = {0};
    const JsonValue *entry = json_parse(arena, str_dup(arena, str_from_cstr(r.out)), &json_error);
    CHECK(entry && entry->type == JSON_OBJECT);
    Str sha = json_str(json_get(entry, "sha256"), S(""));
    CHECK_STR(json_str(json_get(entry, "id"), S("")), S("reach"));
    CHECK_STR(json_str(json_get(entry, "archive"), S("")), S("reach-1.0.0.tar.gz"));
    CHECK_EQ((u32)json_num(json_get(entry, "api"), 0), 2);
    const JsonValue *exec = json_get(json_get(entry, "permissions"), "exec");
    CHECK(exec && exec->type == JSON_ARRAY && exec->item_count == 2);
    snprintf(path, sizeof path, "%s/reach-1.0.0.tar.gz", home);
    char unpacked[512], folder[512];
    CHECK(ext_registry_unpack(path, sha, S("reach"), S("1.0.0"), home, unpacked, sizeof unpacked,
                              folder, sizeof folder, error, sizeof error));
    ext = extension_load(folder, error, sizeof error);
    CHECK(ext != NULL);
    extension_free(ext);

    // Arguments it does not understand: the usage, and 2.
    const ToolResult bad[] = {TOOL("frobnicate"),
                              TOOL("new"),
                              TOOL("check", "a", "b"),
                              TOOL("run", TIDY),
                              TOOL("run", TIDY, "x", "--file"),
                              TOOL("run", TIDY, "x", "--unknown", "y"),
                              TOOL("run", TIDY, "x", "--setting", "novalue"),
                              TOOL("pack", TIDY, "--to", home)};
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK_EQ(bad[i].status, 2);
        CHECK(strstr(bad[i].err, "usage: wye-ext new DIR") != NULL);
    }
    arena_free(arena);
    remove_all(home);
}

// The registry's side of the tool: the public key of a seed, an index signed, the signature
// checked. The seed is RFC 8032's TEST 1, which is published.
// What an update may not do without asking: list a program, a host or an action the installed
// version does not, at any place of its lists. "name:*" covers the action with an argument.
TEST(ext_lists_more_finds_what_was_not_agreed_to) {
    Str exec[] = {S("git"), S("clang-format")}, net[] = {S("a.org"), S("b.org")};
    Str actions[] = {S("save"), S("open-project:*")};
    ExtPermissions agreed = {exec, net, actions, 2, 2, 2};
    ExtPermissions none = {0};
    CHECK(!ext_lists_more(&agreed, &agreed));
    CHECK(!ext_lists_more(&none, &agreed));
    CHECK(ext_lists_more(&agreed, &none));

    Str first_exec[] = {S("curl"), S("git")}, last_exec[] = {S("git"), S("curl")};
    ExtPermissions asks = agreed;
    asks.exec = first_exec;
    CHECK(ext_lists_more(&asks, &agreed));
    asks.exec = last_exec;
    CHECK(ext_lists_more(&asks, &agreed));
    asks.exec_count = 1;
    CHECK(!ext_lists_more(&asks, &agreed));

    Str first_net[] = {S("c.org"), S("a.org")}, last_net[] = {S("a.org"), S("c.org")};
    asks = agreed;
    asks.net = first_net;
    CHECK(ext_lists_more(&asks, &agreed));
    asks.net = last_net;
    CHECK(ext_lists_more(&asks, &agreed));

    Str narrower[] = {S("open-project:/here"), S("save")};
    Str first_act[] = {S("quit"), S("save")}, last_act[] = {S("save"), S("quit")};
    Str wider[] = {S("save:*")};
    asks = agreed;
    asks.actions = narrower;
    CHECK(!ext_lists_more(&asks, &agreed));
    asks.actions = first_act;
    CHECK(ext_lists_more(&asks, &agreed));
    asks.actions = last_act;
    CHECK(ext_lists_more(&asks, &agreed));
    asks.actions = wider;
    asks.action_count = 1;
    CHECK(ext_lists_more(&asks, &agreed));
}

TEST(ext_tool_signs_an_index) {
    Arena *arena = arena_new(0);
    char home[] = "/tmp/wye-ext-sign-XXXXXX", index[300], sig[300], other[300];
    CHECK(mkdtemp(home) != NULL);
    snprintf(index, sizeof index, "%s/index.json", home);
    snprintf(sig, sizeof sig, "%s/index.json.sig", home);
    snprintf(other, sizeof other, "%s/notes.txt", home);
    Str text = S("{\"version\": 2, \"serial\": 41, \"extensions\": []}\n");
    CHECK(os_write_file(index, text));
    CHECK(os_write_file(other, S("not an index\n")));
    const char *key = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";

    // Without the seed nothing is signed, and the seed is never an argument.
    unsetenv(EXT_TOOL_KEY_ENV);
    ToolResult r = TOOL("sign", index);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "$WYE_EXT_KEY must hold the secret seed") != NULL);
    CHECK(!os_file_info(sig).exists);
    CHECK_EQ(TOOL("key").status, 1);
    setenv(EXT_TOOL_KEY_ENV, "9d61", 1);
    CHECK_EQ(TOOL("sign", index).status, 1);
    CHECK(!os_file_info(sig).exists);
    // Nothing is signed yet: verify says so.
    r = TOOL("verify", index, key);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "is not signed") != NULL);

    setenv(EXT_TOOL_KEY_ENV, "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", 1);
    r = TOOL("key");
    CHECK_EQ(r.status, 0);
    CHECK_STR(str_trim(str_from_cstr(r.out)), str_from_cstr(key));
    // Only an index is signed.
    r = TOOL("sign", other);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "not an index of extensions") != NULL);
    r = TOOL("sign", "/nonexistent/index.json");
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "cannot read") != NULL);

    r = TOOL("sign", index);
    CHECK_EQ(r.status, 0);
    CHECK_STR(str_trim(str_from_cstr(r.out)), str_from_cstr(key));
    CHECK(strstr(r.err, "serial 41") != NULL);
    // The seed has done its work: what follows needs the public key alone.
    unsetenv(EXT_TOOL_KEY_ENV);
    Str signature;
    CHECK(os_read_file(arena, sig, &signature));
    CHECK_EQ(signature.len, ED25519_SIGNATURE);
    char error[200];
    CHECK(ext_registry_verify(text, signature, str_from_cstr(key), error, sizeof error));
    r = TOOL("verify", index, key);
    CHECK_EQ(r.status, 0);
    CHECK(strstr(r.out, "is what the key signed") != NULL);

    // Another key, a key that is none, an index changed after it was signed.
    r = TOOL("verify", index, "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "not what the registry's key signed") != NULL);
    r = TOOL("verify", index, "d75a");
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "64 hexadecimal digits") != NULL);
    CHECK(os_write_file(index, S("{\"version\": 2, \"serial\": 42, \"extensions\": []}\n")));
    CHECK_EQ(TOOL("verify", index, key).status, 1);
    r = TOOL("verify", "/nonexistent/index.json", key);
    CHECK_EQ(r.status, 1);
    CHECK(strstr(r.err, "cannot read") != NULL);

    const ToolResult bad[] = {TOOL("key", "x"), TOOL("sign"), TOOL("sign", index, "x"),
                              TOOL("verify", index)};
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) CHECK_EQ(bad[i].status, 2);
    arena_free(arena);
    remove_all(home);
}

#undef TOOL
#undef TIDY
