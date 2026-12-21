// ext/wasm: a WebAssembly interpreter for extensions. Headless.
//
//   WasmModule    a binary module, decoded and validated: nothing of a module
//                 that fails validation ever runs
//   WasmInstance  its memory, globals and table, with the host functions it
//                 imports
//
// What it runs: WebAssembly 1.0 with the additions compilers turn on by
// default (sign extension, saturating conversions, multiple results,
// memory.copy/fill/init, data.drop). No threads, no SIMD, no reference values,
// no exceptions; only functions can be imported.
//
// A module is untrusted. Every memory access is checked, the stacks have a
// fixed size, and every instruction burns fuel, so a module that loops is
// stopped with WASM_TRAP_FUEL. The only way out of the sandbox is the host
// functions given to wasm_instantiate.
#ifndef WYE_WASM_H
#define WYE_WASM_H

#include "base/base.h"
#include "base/str.h"

#define WASM_PAGE 65536u

typedef enum WasmTrap {
    WASM_OK,
    WASM_TRAP_UNREACHABLE, // the instruction of that name
    WASM_TRAP_MEMORY,      // an access outside the memory
    WASM_TRAP_DIVIDE,      // integer division by zero
    WASM_TRAP_OVERFLOW,    // integer overflow in a division or a conversion
    WASM_TRAP_CONVERSION,  // not a number, to an integer
    WASM_TRAP_TABLE,       // an indirect call through an empty or missing entry
    WASM_TRAP_SIGNATURE,   // an indirect call to a function of another type
    WASM_TRAP_STACK,       // calls too deep, or too many values
    WASM_TRAP_FUEL,        // ran for too long
    WASM_TRAP_HOST,        // a host function refused what it was asked
    WASM_TRAP_CALL,        // wasm_call: no such function, wrong argument count, or already running
    // Not a failure: a host function parked the run, and wasm_resume continues it.
    WASM_SUSPENDED,
} WasmTrap;

const char *wasm_trap_name(WasmTrap trap);

typedef struct WasmLimits {
    u32 max_pages;  // memory, in pages of 64 KiB
    u32 max_table;  // entries of the table
    u32 max_depth;  // nested calls
    u32 max_values; // slots of the value stack (locals and operands of every frame)
    u64 fuel;       // instructions before WASM_TRAP_FUEL; refilled with wasm_set_fuel
} WasmLimits;

// 16 MiB of memory, 500 nested calls, 64 Ki values, a hundred million instructions.
WasmLimits wasm_default_limits(void);

typedef struct WasmModule WasmModule;
typedef struct WasmInstance WasmInstance;

// Decodes and validates. NULL on error, with the reason in `error`.
WasmModule *wasm_parse(const u8 *bytes, usize len, char *error, usize error_cap);
void wasm_module_free(WasmModule *module);

// A function of the host. Values are passed as 64-bit slots: an i32 in the
// low half (the high half is zero), floats as their bits. It may read and
// write the instance's memory through wasm_memory, and must not call
// wasm_call. Returning WASM_SUSPENDED parks the run with its stacks intact
// (see wasm_resume); anything else but WASM_OK stops the module with that trap.
typedef WasmTrap (*WasmHostFn)(WasmInstance *inst, void *user, const u64 *args, u64 *result);

typedef struct WasmImport {
    const char *module, *name;
    // Parameters, a colon, the result if any: "ii:i", "I:", ":f". i and I are
    // the 32 and 64 bit integers, f and F the floats.
    const char *signature;
    WasmHostFn fn;
} WasmImport;

// Links the module's imports to `imports` (all of them must be found, with
// the same types), sets up memory, globals and table, and runs the start
// function if there is one. The module must outlive the instance.
WasmInstance *wasm_instantiate(const WasmModule *module, const WasmImport *imports, u32 count,
                               void *user, const WasmLimits *limits, char *error, usize error_cap);
void wasm_instance_free(WasmInstance *inst);

// Whether a function is exported under this name, and its numbers of
// parameters and results.
bool wasm_exports(const WasmModule *module, Str name, u32 *params, u32 *results);
// Calls an exported function. `results` gets as many slots as it returns.
WasmTrap wasm_call(WasmInstance *inst, Str name, const u64 *args, u32 arg_count, u64 *results,
                   u32 result_count);
// Continues a run that a host function suspended: to the module, that
// function returns `result` (ignored when it returns nothing). The answer is
// wasm_call's: WASM_OK with the results the call asked for, a trap, or
// WASM_SUSPENDED again. Fuel is not refilled: a caller that counts it per
// stretch sets it first. WASM_TRAP_CALL when no run is suspended.
// A suspended instance takes no other call, and may be freed as it is.
WasmTrap wasm_resume(WasmInstance *inst, u64 result, u64 *results);
bool wasm_suspended(const WasmInstance *inst);
// A pointer to `len` bytes of the memory at `addr`, or NULL when they are not
// all inside it. Valid until the instance runs again.
u8 *wasm_memory(WasmInstance *inst, u32 addr, u32 len);
u32 wasm_memory_pages(const WasmInstance *inst);
void wasm_set_fuel(WasmInstance *inst, u64 fuel);
u64 wasm_fuel(const WasmInstance *inst);

#endif
