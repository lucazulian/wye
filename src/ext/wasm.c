// The interpreter in three parts: the decoder, which also validates and turns
// each function body into an array of fixed-size instructions with its
// branches resolved; instantiation; and the loop that runs those instructions.
//
// Validation is what makes the loop safe without checks of its own: it proves
// the height and the types of the operand stack at every instruction, so the
// loop only checks what depends on values (addresses, divisors, table
// entries, the depth of calls, fuel).
#include "ext/wasm.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

// Values in memory are little-endian, and are read with memcpy.
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "the interpreter needs a little-endian host");

enum { T_ANY = 0, T_I32 = 0x7F, T_I64 = 0x7E, T_F32 = 0x7D, T_F64 = 0x7C };

enum {
    MAX_MODULE = 64 << 20,
    MAX_TYPES = 4096,
    MAX_PARAMS = 1000,
    MAX_LOCALS = 50000,
    MAX_EXPORTS = 4096,
    // More than any real module declares; each is memory taken before anything runs.
    MAX_IMPORTS = 1 << 16,
    MAX_FUNCTIONS = 1 << 20,
    MAX_GLOBALS = 1 << 16,
    MAX_SEGMENTS = 1 << 16, // of elements, and of data
    MAX_ELEMENTS = 1 << 20, // in one segment
};

// Instructions as they run. Most keep the number of their opcode; the ones of
// the 0xFC group are at OP_FC + their number; structured control is gone,
// replaced by jumps.
enum {
    OP_UNREACHABLE = 0x00,
    OP_BR_UNLESS = 0x04, // jumps to `a` when the value on top is zero
    OP_JUMP = 0x05,      // to `a`
    OP_BR = 0x0C,        // to `a`, keeping the top values: see branch()
    OP_BR_IF = 0x0D,
    OP_BR_TABLE = 0x0E, // followed by a + 1 OP_BR, the last one the default
    OP_RETURN = 0x0F,
    OP_CALL = 0x10,
    OP_CALL_INDIRECT = 0x11,
    OP_DROP = 0x1A,
    OP_SELECT = 0x1B,
    OP_LOCAL_GET = 0x20,
    OP_LOCAL_SET = 0x21,
    OP_LOCAL_TEE = 0x22,
    OP_GLOBAL_GET = 0x23,
    OP_GLOBAL_SET = 0x24,
    OP_MEMORY_SIZE = 0x3F,
    OP_MEMORY_GROW = 0x40,
    OP_I32_CONST = 0x41,
    OP_I64_CONST = 0x42,
    OP_F32_CONST = 0x43,
    OP_F64_CONST = 0x44,
    OP_FC = 0x100,
    OP_MEMORY_INIT = OP_FC + 8,
    OP_DATA_DROP = OP_FC + 9,
    OP_MEMORY_COPY = OP_FC + 10,
    OP_MEMORY_FILL = OP_FC + 11,
};

typedef struct FuncType {
    const u8 *params, *results;
    u32 nparams, nresults;
    u32 canon; // the first type with the same parameters and results
} FuncType;

typedef struct Instr {
    u32 op, a;
    u64 imm;
} Instr;

typedef struct Func {
    u32 nparams, nresults;
    u32 nlocals;    // parameters included
    u32 max_height; // of its operand stack
    Instr *code;
    u32 code_len;
} Func;

typedef struct ImportDef {
    Str module, name;
} ImportDef;

typedef struct Global {
    u8 type;
    bool mutable;
    u64 init;
} Global;

typedef struct Export {
    Str name;
    u8 kind; // 0 function, 1 table, 2 memory, 3 global
    u32 index;
} Export;

typedef struct Data {
    bool passive;
    u32 offset;
    const u8 *bytes;
    u32 len;
} Data;

typedef struct Elem {
    u32 offset;
    u32 *funcs; // UINT32_MAX for an empty entry
    u32 count;
} Elem;

struct WasmModule {
    Arena *arena;
    FuncType *types;
    u32 type_count;
    ImportDef *imports;
    u32 import_count;
    u32 *func_types; // of every function, the imported ones first
    u32 func_total;
    Func *funcs; // the ones defined here
    u32 func_count;
    bool has_table, has_memory, has_start, has_data_count;
    u32 table_min, table_max;
    u32 mem_min, mem_max; // pages
    Global *globals;
    u32 global_count;
    Export *exports;
    u32 export_count;
    u32 start;
    Elem *elems; // the active ones
    u32 elem_count;
    Data *datas;
    u32 data_count, declared_data;
};

// --- decoding -------------------------------------------------------------------

typedef enum CtrlKind { C_FUNC, C_BLOCK, C_LOOP, C_IF, C_ELSE } CtrlKind;

#define NO_FIXUP UINT32_MAX

// An open block while a body is validated.
typedef struct Ctrl {
    CtrlKind kind;
    bool unreachable; // the rest of the block cannot run: its stack is whatever is asked
    const u8 *params, *results;
    u32 nparams, nresults;
    u32 height;    // of the operand stack below the block
    u32 loop_pc;   // where a branch to a loop goes
    u32 fixups;    // chain, through `a`, of the jumps to the block's end
    u32 else_jump; // the jump an `if` makes when its condition is false
} Ctrl;

typedef struct Parser {
    jmp_buf failed;
    char *error;
    usize error_cap;
    WasmModule *m;
    const u8 *start, *p, *end;
    // The function being validated.
    Array(u8) opds;
    Array(Ctrl) ctrls;
    Array(Instr) code;
    Array(u8) locals;
    U32Array labels;
    u32 max_height;
} Parser;

WYE_NORETURN static void fail(Parser *p, const char *fmt, ...) WYE_PRINTF(2, 3);
static void fail(Parser *p, const char *fmt, ...) {
    if (p->error && p->error_cap) {
        va_list args;
        va_start(args, fmt);
        int n = snprintf(p->error, p->error_cap, "byte %zu: ", (usize)(p->p - p->start));
        if (n > 0 && (usize)n < p->error_cap)
            vsnprintf(p->error + n, p->error_cap - (usize)n, fmt, args);
        va_end(args);
    }
    longjmp(p->failed, 1);
}

static u8 rd_byte(Parser *p) {
    if (p->p >= p->end) fail(p, "the module ends too early");
    return *p->p++;
}

static const u8 *rd_bytes(Parser *p, usize n) {
    if ((usize)(p->end - p->p) < n) fail(p, "the module ends too early");
    const u8 *at = p->p;
    p->p += n;
    return at;
}

// LEB128, of at most `bits` bits.
static u64 rd_leb(Parser *p, u32 bits, bool is_signed) {
    u64 result = 0;
    u32 shift = 0, max_bytes = (bits + 6) / 7;
    u8 b;
    for (u32 i = 0;; i++) {
        if (i >= max_bytes) fail(p, "a number is too long");
        b = rd_byte(p);
        result |= (u64)(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) break;
    }
    if (is_signed && shift < 64 && (b & 0x40)) result |= ~(u64)0 << shift;
    return result;
}

static u32 rd_u32(Parser *p) {
    u64 v = rd_leb(p, 32, false);
    if (v > UINT32_MAX) fail(p, "a number is too large");
    return (u32)v;
}

static i64 rd_signed(Parser *p, u32 bits) {
    i64 v = (i64)rd_leb(p, bits, true);
    if (bits < 64 && (v < -((i64)1 << (bits - 1)) || v >= ((i64)1 << (bits - 1))))
        fail(p, "a number is too large");
    return v;
}

// A count of things that take at least a byte each: never more than what is left.
static u32 rd_count(Parser *p) {
    u32 n = rd_u32(p);
    if (n > (usize)(p->end - p->p)) fail(p, "a count is larger than the module");
    return n;
}

static u8 rd_valtype(Parser *p) {
    u8 t = rd_byte(p);
    if (t != T_I32 && t != T_I64 && t != T_F32 && t != T_F64)
        fail(p, "unsupported value type 0x%02x", t);
    return t;
}

static Str rd_name(Parser *p) {
    u32 n = rd_count(p);
    Str raw = {(const char *)rd_bytes(p, n), n};
    if (!utf8_valid(raw)) fail(p, "a name is not UTF-8");
    return str_dup(p->m->arena, raw);
}

static void rd_limits(Parser *p, u32 *min, u32 *max, u32 most) {
    u8 flags = rd_byte(p);
    if (flags > 1) fail(p, "unsupported limits (shared or 64-bit memory)");
    *min = rd_u32(p);
    *max = flags ? rd_u32(p) : most;
    if (*min > most || (flags && *max > most)) fail(p, "limits out of range");
    if (*max < *min) fail(p, "limits with a maximum below the minimum");
}

// A constant initialiser: one constant and `end`.
static u64 rd_const(Parser *p, u8 want) {
    u8 op = rd_byte(p), type;
    u64 value;
    switch (op) {
    case OP_I32_CONST:
        value = (u32)rd_signed(p, 32), type = T_I32;
        break;
    case OP_I64_CONST:
        value = (u64)rd_signed(p, 64), type = T_I64;
        break;
    case OP_F32_CONST: {
        u32 bits;
        memcpy(&bits, rd_bytes(p, 4), 4);
        value = bits, type = T_F32;
        break;
    }
    case OP_F64_CONST:
        memcpy(&value, rd_bytes(p, 8), 8), type = T_F64;
        break;
    default:
        fail(p, "unsupported constant expression (0x%02x)", op);
    }
    if (type != want) fail(p, "a constant of the wrong type");
    if (rd_byte(p) != 0x0B) fail(p, "a constant expression must be one constant");
    return value;
}

static void section_types(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_TYPES) fail(p, "too many types");
    m->types = arena_alloc_n(m->arena, FuncType, n);
    for (u32 i = 0; i < n; i++) {
        FuncType *t = &m->types[i];
        if (rd_byte(p) != 0x60) fail(p, "not a function type");
        for (int part = 0; part < 2; part++) {
            u32 count = rd_count(p);
            if (count > MAX_PARAMS) fail(p, "too many parameters or results");
            u8 *list = arena_alloc_n(m->arena, u8, count);
            for (u32 k = 0; k < count; k++) list[k] = rd_valtype(p);
            if (part == 0)
                t->params = list, t->nparams = count;
            else
                t->results = list, t->nresults = count;
        }
        t->canon = i;
        for (u32 k = 0; k < i; k++) {
            const FuncType *o = &m->types[k];
            if (o->nparams != t->nparams || o->nresults != t->nresults) continue;
            if (t->nparams && memcmp(o->params, t->params, t->nparams) != 0) continue;
            if (t->nresults && memcmp(o->results, t->results, t->nresults) != 0) continue;
            t->canon = k;
            break;
        }
        m->type_count = i + 1;
    }
}

static void section_imports(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_IMPORTS) fail(p, "too many imports");
    m->imports = arena_alloc_n(m->arena, ImportDef, n);
    m->func_types = arena_alloc_n(m->arena, u32, n);
    for (u32 i = 0; i < n; i++) {
        m->imports[i].module = rd_name(p);
        m->imports[i].name = rd_name(p);
        if (rd_byte(p) != 0) fail(p, "only functions can be imported");
        u32 type = rd_u32(p);
        if (type >= m->type_count) fail(p, "an import of a type that is not there");
        m->func_types[i] = type;
    }
    m->import_count = m->func_total = n;
}

static void section_functions(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_FUNCTIONS) fail(p, "too many functions");
    u32 *types = arena_alloc_n(m->arena, u32, m->import_count + n);
    if (m->import_count) memcpy(types, m->func_types, m->import_count * sizeof(u32));
    for (u32 i = 0; i < n; i++) {
        u32 type = rd_u32(p);
        if (type >= m->type_count) fail(p, "a function of a type that is not there");
        types[m->import_count + i] = type;
    }
    m->func_types = types;
    m->funcs = arena_alloc_n(m->arena, Func, n);
    m->func_count = n;
    m->func_total = m->import_count + n;
}

static void section_tables(Parser *p) {
    u32 n = rd_count(p);
    if (n > 1) fail(p, "more than one table");
    if (!n) return;
    if (rd_byte(p) != 0x70) fail(p, "a table of something else than functions");
    rd_limits(p, &p->m->table_min, &p->m->table_max, UINT32_MAX);
    p->m->has_table = true;
}

static void section_memories(Parser *p) {
    u32 n = rd_count(p);
    if (n > 1) fail(p, "more than one memory");
    if (!n) return;
    rd_limits(p, &p->m->mem_min, &p->m->mem_max, 65536);
    p->m->has_memory = true;
}

static void section_globals(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_GLOBALS) fail(p, "too many globals");
    m->globals = arena_alloc_n(m->arena, Global, n);
    for (u32 i = 0; i < n; i++) {
        Global *g = &m->globals[i];
        g->type = rd_valtype(p);
        u8 mut = rd_byte(p);
        if (mut > 1) fail(p, "a global neither constant nor variable");
        g->mutable = mut == 1;
        g->init = rd_const(p, g->type);
    }
    m->global_count = n;
}

static void section_exports(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_EXPORTS) fail(p, "too many exports");
    m->exports = arena_alloc_n(m->arena, Export, n);
    for (u32 i = 0; i < n; i++) {
        Export *e = &m->exports[i];
        e->name = rd_name(p);
        e->kind = rd_byte(p);
        e->index = rd_u32(p);
        u32 limit = e->kind == 0   ? m->func_total
                    : e->kind == 1 ? m->has_table
                    : e->kind == 2 ? m->has_memory
                    : e->kind == 3 ? m->global_count
                                   : 0;
        if (e->index >= limit) fail(p, "an export of something that is not there");
        for (u32 k = 0; k < i; k++)
            if (str_eq(m->exports[k].name, e->name)) fail(p, "two exports with the same name");
        m->export_count = i + 1;
    }
}

static void section_start(Parser *p) {
    WasmModule *m = p->m;
    m->start = rd_u32(p);
    if (m->start >= m->func_total) fail(p, "the start function is not there");
    const FuncType *t = &m->types[m->func_types[m->start]];
    if (t->nparams || t->nresults) fail(p, "the start function takes or returns values");
    m->has_start = true;
}

static void section_elements(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_SEGMENTS) fail(p, "too many element segments");
    m->elems = arena_alloc_n(m->arena, Elem, n);
    for (u32 i = 0; i < n; i++) {
        u32 flags = rd_u32(p);
        if (flags > 7) fail(p, "unsupported element segment");
        bool active = !(flags & 1), exprs = (flags & 4) != 0;
        u32 offset = 0;
        if (active) {
            if ((flags & 2) && rd_u32(p) != 0) fail(p, "elements for a table that is not there");
            if (!m->has_table) fail(p, "elements without a table");
            offset = (u32)rd_const(p, T_I32);
        }
        // Without the "explicit" bit an active segment is of functions.
        if (!active || (flags & 2)) {
            u8 kind = rd_byte(p);
            if (kind != (exprs ? 0x70 : 0x00)) fail(p, "elements that are not functions");
        }
        u32 count = rd_count(p);
        if (count > MAX_ELEMENTS) fail(p, "too many elements in a segment");
        u32 *funcs = arena_alloc_n(m->arena, u32, count);
        for (u32 k = 0; k < count; k++) {
            if (!exprs) {
                funcs[k] = rd_u32(p);
            } else {
                u8 op = rd_byte(p);
                if (op == 0xD2) {
                    funcs[k] = rd_u32(p);
                } else if (op == 0xD0 && rd_byte(p) == 0x70) {
                    funcs[k] = UINT32_MAX;
                } else {
                    fail(p, "unsupported element expression");
                }
                if (rd_byte(p) != 0x0B) fail(p, "unsupported element expression");
            }
            if (funcs[k] != UINT32_MAX && funcs[k] >= m->func_total)
                fail(p, "an element that is not a function of the module");
        }
        // Passive and declarative segments are only read: nothing uses them.
        if (active) m->elems[m->elem_count++] = (Elem){offset, funcs, count};
    }
}

static void section_data(Parser *p) {
    WasmModule *m = p->m;
    u32 n = rd_count(p);
    if (n > MAX_SEGMENTS) fail(p, "too many data segments");
    if (m->has_data_count && n != m->declared_data)
        fail(p, "the data count does not match the data");
    m->datas = arena_alloc_n(m->arena, Data, n);
    for (u32 i = 0; i < n; i++) {
        Data *d = &m->datas[i];
        u32 flags = rd_u32(p);
        if (flags > 2) fail(p, "unsupported data segment");
        d->passive = flags == 1;
        if (!d->passive) {
            if (flags == 2 && rd_u32(p) != 0) fail(p, "data for a memory that is not there");
            if (!m->has_memory) fail(p, "data without a memory");
            d->offset = (u32)rd_const(p, T_I32);
        }
        d->len = rd_count(p);
        const u8 *bytes = rd_bytes(p, d->len);
        u8 *copy = arena_push(m->arena, MAX(d->len, 1), 1);
        if (d->len) memcpy(copy, bytes, d->len);
        d->bytes = copy;
    }
    m->data_count = n;
}

// --- validating a function body ---------------------------------------------------

static void push_opd(Parser *p, u8 type) {
    array_push(&p->opds, type);
    if (p->opds.len > p->max_height) p->max_height = (u32)p->opds.len;
}

static u8 pop_opd(Parser *p) {
    const Ctrl *c = &array_last(&p->ctrls);
    if (p->opds.len == c->height) {
        if (c->unreachable) return T_ANY;
        fail(p, "an instruction needs a value that is not there");
    }
    return array_pop(&p->opds);
}

static u8 pop_expect(Parser *p, u8 want) {
    u8 got = pop_opd(p);
    if (got != want && got != T_ANY && want != T_ANY) fail(p, "a value of the wrong type");
    return got;
}

static void pop_list(Parser *p, const u8 *types, u32 count) {
    for (u32 i = count; i-- > 0;) pop_expect(p, types[i]);
}

static void push_list(Parser *p, const u8 *types, u32 count) {
    for (u32 i = 0; i < count; i++) push_opd(p, types[i]);
}

static void set_unreachable(Parser *p) {
    Ctrl *c = &array_last(&p->ctrls);
    p->opds.len = c->height;
    c->unreachable = true;
}

static u32 emit(Parser *p, u32 op, u32 a, u64 imm) {
    if (p->code.len >= UINT32_MAX - 1) fail(p, "a function is too long");
    Instr in = {op, a, imm};
    array_push(&p->code, in);
    return (u32)p->code.len - 1;
}

static void push_ctrl(Parser *p, CtrlKind kind, FuncType type) {
    Ctrl c = {.kind = kind,
              .params = type.params,
              .results = type.results,
              .nparams = type.nparams,
              .nresults = type.nresults,
              .height = (u32)p->opds.len,
              .loop_pc = (u32)p->code.len,
              .fixups = NO_FIXUP,
              .else_jump = NO_FIXUP};
    array_push(&p->ctrls, c);
    push_list(p, type.params, type.nparams);
}

static Ctrl pop_ctrl(Parser *p) {
    Ctrl c = array_last(&p->ctrls);
    pop_list(p, c.results, c.nresults);
    if (p->opds.len != c.height) fail(p, "a block leaves values behind");
    p->ctrls.len--;
    return c;
}

static const Ctrl *label(Parser *p, u32 depth) {
    if (depth >= p->ctrls.len) fail(p, "a branch out of every block");
    return &p->ctrls.items[p->ctrls.len - 1 - depth];
}

// A branch carries the values the target expects (the results of a block,
// the parameters of a loop) and drops what lies between them and the
// target's own height.
static void emit_branch(Parser *p, u32 op, u32 depth) {
    Ctrl *c = (Ctrl *)label(p, depth);
    bool loop = c->kind == C_LOOP;
    u32 arity = loop ? c->nparams : c->nresults;
    u64 imm = (u64)arity << 32 | ((u32)p->locals.len + c->height);
    u32 at = emit(p, op, loop ? c->loop_pc : c->fixups, imm);
    if (!loop) c->fixups = at;
}

static void label_types(const Ctrl *c, const u8 **types, u32 *count) {
    *types = c->kind == C_LOOP ? c->params : c->results;
    *count = c->kind == C_LOOP ? c->nparams : c->nresults;
}

static FuncType rd_blocktype(Parser *p) {
    static const u8 single[] = {T_I32, T_I64, T_F32, T_F64};
    if (p->p >= p->end) fail(p, "the module ends too early");
    u8 b = *p->p;
    if (b == 0x40) {
        p->p++;
        return (FuncType){0};
    }
    if (b == T_I32 || b == T_I64 || b == T_F32 || b == T_F64) {
        p->p++;
        return (FuncType){.results = &single[T_I32 - b], .nresults = 1};
    }
    i64 index = rd_signed(p, 33);
    if (index < 0 || index >= p->m->type_count) fail(p, "a block of a type that is not there");
    return p->m->types[index];
}

static void numeric_types(u32 op, u8 *a, u8 *b, u8 *out) {
    static const u8 conv[][2] = {
        {T_I64, T_I32}, {T_F32, T_I32}, {T_F32, T_I32}, {T_F64, T_I32}, {T_F64, T_I32},
        {T_I32, T_I64}, {T_I32, T_I64}, {T_F32, T_I64}, {T_F32, T_I64}, {T_F64, T_I64},
        {T_F64, T_I64}, {T_I32, T_F32}, {T_I32, T_F32}, {T_I64, T_F32}, {T_I64, T_F32},
        {T_F64, T_F32}, {T_I32, T_F64}, {T_I32, T_F64}, {T_I64, T_F64}, {T_I64, T_F64},
        {T_F32, T_F64}, {T_F32, T_I32}, {T_F64, T_I64}, {T_I32, T_F32}, {T_I64, T_F64},
        {T_I32, T_I32}, {T_I32, T_I32}, {T_I64, T_I64}, {T_I64, T_I64}, {T_I64, T_I64}};
    _Static_assert(ARRAY_LEN(conv) == 0xC4 - 0xA7 + 1, "one entry per conversion");
    *b = 0;
    if (op == 0x45)
        *a = T_I32, *out = T_I32;
    else if (op <= 0x4F)
        *a = *b = T_I32, *out = T_I32;
    else if (op == 0x50)
        *a = T_I64, *out = T_I32;
    else if (op <= 0x5A)
        *a = *b = T_I64, *out = T_I32;
    else if (op <= 0x60)
        *a = *b = T_F32, *out = T_I32;
    else if (op <= 0x66)
        *a = *b = T_F64, *out = T_I32;
    else if (op <= 0x69)
        *a = T_I32, *out = T_I32;
    else if (op <= 0x78)
        *a = *b = T_I32, *out = T_I32;
    else if (op <= 0x7B)
        *a = T_I64, *out = T_I64;
    else if (op <= 0x8A)
        *a = *b = T_I64, *out = T_I64;
    else if (op <= 0x91)
        *a = T_F32, *out = T_F32;
    else if (op <= 0x98)
        *a = *b = T_F32, *out = T_F32;
    else if (op <= 0x9F)
        *a = T_F64, *out = T_F64;
    else if (op <= 0xA6)
        *a = *b = T_F64, *out = T_F64;
    else
        *a = conv[op - 0xA7][0], *out = conv[op - 0xA7][1];
}

static u64 rd_memarg(Parser *p, u32 natural) {
    if (!p->m->has_memory) fail(p, "a memory instruction without a memory");
    u32 align = rd_u32(p);
    if (align > natural) fail(p, "an alignment larger than the access");
    return rd_u32(p);
}

static void need_memory(Parser *p) {
    if (!p->m->has_memory) fail(p, "a memory instruction without a memory");
}

static void step(Parser *p) {
    WasmModule *m = p->m;
    u32 op = rd_byte(p);
    switch (op) {
    case 0x00:
        emit(p, OP_UNREACHABLE, 0, 0);
        set_unreachable(p);
        break;
    case 0x01:
        break;
    case 0x02:
    case 0x03: {
        FuncType t = rd_blocktype(p);
        pop_list(p, t.params, t.nparams);
        push_ctrl(p, op == 0x02 ? C_BLOCK : C_LOOP, t);
        break;
    }
    case 0x04: {
        FuncType t = rd_blocktype(p);
        pop_expect(p, T_I32);
        pop_list(p, t.params, t.nparams);
        u32 jump = emit(p, OP_BR_UNLESS, 0, 0);
        push_ctrl(p, C_IF, t);
        array_last(&p->ctrls).else_jump = jump;
        break;
    }
    case 0x05: {
        if (array_last(&p->ctrls).kind != C_IF) fail(p, "else without if");
        Ctrl c = pop_ctrl(p);
        u32 jump = emit(p, OP_JUMP, c.fixups, 0);
        p->code.items[c.else_jump].a = (u32)p->code.len;
        FuncType t = {c.params, c.results, c.nparams, c.nresults, 0};
        push_ctrl(p, C_ELSE, t);
        array_last(&p->ctrls).fixups = jump;
        break;
    }
    case 0x0B: {
        Ctrl c = pop_ctrl(p);
        u32 here = (u32)p->code.len;
        if (c.kind == C_IF) {
            // Without an else, what comes in must be what goes out.
            if (c.nparams != c.nresults ||
                (c.nparams && memcmp(c.params, c.results, c.nparams) != 0))
                fail(p, "an if without else that should produce values");
            p->code.items[c.else_jump].a = here;
        }
        for (u32 at = c.fixups; at != NO_FIXUP;) {
            u32 next = p->code.items[at].a;
            p->code.items[at].a = here;
            at = next;
        }
        if (c.kind == C_FUNC)
            emit(p, OP_RETURN, 0, 0);
        else
            push_list(p, c.results, c.nresults);
        break;
    }
    case 0x0C: {
        u32 depth = rd_u32(p);
        const u8 *types;
        u32 count;
        label_types(label(p, depth), &types, &count);
        pop_list(p, types, count);
        emit_branch(p, OP_BR, depth);
        set_unreachable(p);
        break;
    }
    case 0x0D: {
        u32 depth = rd_u32(p);
        const u8 *types;
        u32 count;
        label_types(label(p, depth), &types, &count);
        pop_expect(p, T_I32);
        pop_list(p, types, count);
        push_list(p, types, count);
        emit_branch(p, OP_BR_IF, depth);
        break;
    }
    case 0x0E: {
        u32 n = rd_count(p);
        array_clear(&p->labels);
        for (u32 i = 0; i <= n; i++) array_push(&p->labels, rd_u32(p));
        const u8 *types, *def_types;
        u32 count, def_count;
        label_types(label(p, p->labels.items[n]), &def_types, &def_count);
        pop_expect(p, T_I32);
        emit(p, OP_BR_TABLE, n, 0);
        for (u32 i = 0; i <= n; i++) {
            label_types(label(p, p->labels.items[i]), &types, &count);
            if (count != def_count) fail(p, "branch targets that expect different values");
            // Checked against the stack as it is; in dead code anything fits.
            usize before = p->opds.len;
            pop_list(p, types, count);
            p->opds.len = before;
            emit_branch(p, OP_BR, p->labels.items[i]);
        }
        pop_list(p, def_types, def_count);
        set_unreachable(p);
        break;
    }
    case 0x0F:
        pop_list(p, p->ctrls.items[0].results, p->ctrls.items[0].nresults);
        emit(p, OP_RETURN, 0, 0);
        set_unreachable(p);
        break;
    case 0x10: {
        u32 index = rd_u32(p);
        if (index >= m->func_total) fail(p, "a call to a function that is not there");
        const FuncType *t = &m->types[m->func_types[index]];
        pop_list(p, t->params, t->nparams);
        push_list(p, t->results, t->nresults);
        emit(p, OP_CALL, index, 0);
        break;
    }
    case 0x11: {
        u32 type = rd_u32(p);
        if (type >= m->type_count) fail(p, "an indirect call of a type that is not there");
        if (rd_u32(p) != 0 || !m->has_table) fail(p, "an indirect call without a table");
        const FuncType *t = &m->types[type];
        pop_expect(p, T_I32);
        pop_list(p, t->params, t->nparams);
        push_list(p, t->results, t->nresults);
        emit(p, OP_CALL_INDIRECT, t->canon, 0);
        break;
    }
    case 0x1A:
        pop_opd(p);
        emit(p, OP_DROP, 0, 0);
        break;
    case 0x1B: {
        pop_expect(p, T_I32);
        u8 x = pop_opd(p), y = pop_opd(p);
        if (x != y && x != T_ANY && y != T_ANY) fail(p, "select between values of two types");
        push_opd(p, x != T_ANY ? x : y);
        emit(p, OP_SELECT, 0, 0);
        break;
    }
    case 0x1C: {
        if (rd_u32(p) != 1) fail(p, "select with more than one type");
        u8 t = rd_valtype(p);
        pop_expect(p, T_I32);
        pop_expect(p, t);
        pop_expect(p, t);
        push_opd(p, t);
        emit(p, OP_SELECT, 0, 0);
        break;
    }
    case 0x20:
    case 0x21:
    case 0x22: {
        u32 index = rd_u32(p);
        if (index >= p->locals.len) fail(p, "a local that is not there");
        u8 t = p->locals.items[index];
        if (op != 0x20) pop_expect(p, t);
        if (op != 0x21) push_opd(p, t);
        emit(p, op, index, 0);
        break;
    }
    case 0x23:
    case 0x24: {
        u32 index = rd_u32(p);
        if (index >= m->global_count) fail(p, "a global that is not there");
        if (op == 0x23) {
            push_opd(p, m->globals[index].type);
        } else {
            if (!m->globals[index].mutable) fail(p, "a constant global is assigned");
            pop_expect(p, m->globals[index].type);
        }
        emit(p, op, index, 0);
        break;
    }
    case 0x3F:
    case 0x40:
        need_memory(p);
        if (rd_byte(p) != 0) fail(p, "a memory that is not there");
        if (op == 0x40) pop_expect(p, T_I32);
        push_opd(p, T_I32);
        emit(p, op, 0, 0);
        break;
    case OP_I32_CONST:
        emit(p, op, 0, (u32)rd_signed(p, 32));
        push_opd(p, T_I32);
        break;
    case OP_I64_CONST:
        emit(p, op, 0, (u64)rd_signed(p, 64));
        push_opd(p, T_I64);
        break;
    case OP_F32_CONST: {
        u32 bits;
        memcpy(&bits, rd_bytes(p, 4), 4);
        emit(p, op, 0, bits);
        push_opd(p, T_F32);
        break;
    }
    case OP_F64_CONST: {
        u64 bits;
        memcpy(&bits, rd_bytes(p, 8), 8);
        emit(p, op, 0, bits);
        push_opd(p, T_F64);
        break;
    }
    case 0xFC: {
        u32 sub = rd_u32(p);
        if (sub <= 7) {
            pop_expect(p, sub & 2 ? T_F64 : T_F32);
            push_opd(p, sub & 4 ? T_I64 : T_I32);
            emit(p, OP_FC + sub, 0, 0);
            break;
        }
        if (sub > 11) fail(p, "unsupported instruction 0xfc %u", sub);
        if (sub != 9) need_memory(p);
        u32 index = 0;
        if (sub == 8 || sub == 9) {
            index = rd_u32(p);
            if (!m->has_data_count || index >= m->declared_data)
                fail(p, "a data segment that is not there");
        }
        if (sub != 9 && rd_byte(p) != 0) fail(p, "a memory that is not there");
        if (sub == 10 && rd_byte(p) != 0) fail(p, "a memory that is not there");
        if (sub != 9) {
            pop_expect(p, T_I32);
            pop_expect(p, T_I32);
            pop_expect(p, T_I32);
        }
        emit(p, OP_FC + sub, index, 0);
        break;
    }
    default:
        if (op >= 0x28 && op <= 0x35) {
            static const u8 type[] = {T_I32, T_I64, T_F32, T_F64, T_I32, T_I32, T_I32,
                                      T_I32, T_I64, T_I64, T_I64, T_I64, T_I64, T_I64};
            static const u8 align[] = {2, 3, 2, 3, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2};
            u64 offset = rd_memarg(p, align[op - 0x28]);
            pop_expect(p, T_I32);
            push_opd(p, type[op - 0x28]);
            emit(p, op, 0, offset);
        } else if (op >= 0x36 && op <= 0x3E) {
            static const u8 type[] = {T_I32, T_I64, T_F32, T_F64, T_I32,
                                      T_I32, T_I64, T_I64, T_I64};
            static const u8 align[] = {2, 3, 2, 3, 0, 1, 0, 1, 2};
            u64 offset = rd_memarg(p, align[op - 0x36]);
            pop_expect(p, type[op - 0x36]);
            pop_expect(p, T_I32);
            emit(p, op, 0, offset);
        } else if (op >= 0x45 && op <= 0xC4) {
            u8 a, b, out;
            numeric_types(op, &a, &b, &out);
            if (b) pop_expect(p, b);
            pop_expect(p, a);
            push_opd(p, out);
            emit(p, op, 0, 0);
        } else {
            fail(p, "unsupported instruction 0x%02x", op);
        }
    }
}

static void function_body(Parser *p, u32 index) {
    WasmModule *m = p->m;
    Func *f = &m->funcs[index];
    const FuncType *t = &m->types[m->func_types[m->import_count + index]];
    u32 size = rd_count(p);
    const u8 *module_end = p->end;
    p->end = p->p + size;

    array_clear(&p->locals);
    array_append(&p->locals, t->params, t->nparams);
    u32 groups = rd_count(p);
    for (u32 i = 0; i < groups; i++) {
        u32 n = rd_u32(p);
        u8 type = rd_valtype(p);
        if (n > MAX_LOCALS || p->locals.len + n > MAX_LOCALS) fail(p, "too many local variables");
        array_reserve(&p->locals, p->locals.len + n);
        if (n) memset(p->locals.items + p->locals.len, type, n);
        p->locals.len += n;
    }
    array_clear(&p->opds);
    array_clear(&p->ctrls);
    array_clear(&p->code);
    p->max_height = 0;
    push_ctrl(p, C_FUNC, (FuncType){.results = t->results, .nresults = t->nresults});
    while (p->ctrls.len) step(p);
    if (p->p != p->end) fail(p, "a function goes on after its end");
    p->end = module_end;

    f->nparams = t->nparams;
    f->nresults = t->nresults;
    f->nlocals = (u32)p->locals.len;
    f->max_height = p->max_height;
    f->code_len = (u32)p->code.len;
    f->code = arena_push(m->arena, p->code.len * sizeof(Instr), _Alignof(Instr));
    memcpy(f->code, p->code.items, p->code.len * sizeof(Instr));
}

static void parse(Parser *p) {
    WasmModule *m = p->m;
    static const u8 magic[8] = {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00};
    if ((usize)(p->end - p->p) < 8 || memcmp(p->p, magic, 8) != 0)
        fail(p, "not a WebAssembly module (version 1)");
    p->p += 8;
    // The order sections come in: the data count sits between elements and code.
    static const u8 rank[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 10};
    u32 last = 0, bodies = 0;
    bool have_code = false;
    while (p->p < p->end) {
        u8 id = rd_byte(p);
        u32 size = rd_u32(p);
        if (size > (usize)(p->end - p->p)) fail(p, "a section is larger than the module");
        const u8 *module_end = p->end;
        p->end = p->p + size;
        if (id == 0) {
            rd_name(p); // custom sections: names, producers. Nothing we use.
            p->p = p->end;
            p->end = module_end;
            continue;
        }
        if (id >= ARRAY_LEN(rank)) fail(p, "unknown section %u", id);
        if (rank[id] <= last) fail(p, "sections out of order");
        last = rank[id];
        switch (id) {
        case 1:
            section_types(p);
            break;
        case 2:
            section_imports(p);
            break;
        case 3:
            section_functions(p);
            break;
        case 4:
            section_tables(p);
            break;
        case 5:
            section_memories(p);
            break;
        case 6:
            section_globals(p);
            break;
        case 7:
            section_exports(p);
            break;
        case 8:
            section_start(p);
            break;
        case 9:
            section_elements(p);
            break;
        case 12:
            m->declared_data = rd_u32(p);
            m->has_data_count = true;
            break;
        case 10:
            bodies = rd_count(p);
            if (bodies != m->func_count) fail(p, "the code does not match the functions");
            for (u32 i = 0; i < bodies; i++) function_body(p, i);
            have_code = true;
            break;
        default:
            section_data(p);
        }
        if (p->p != p->end) fail(p, "a section is longer than its contents");
        p->end = module_end;
    }
    if (m->func_count && !have_code) fail(p, "functions without code");
    if (m->has_data_count && m->declared_data != m->data_count)
        fail(p, "the data count does not match the data");
}

// Not inlined, and nothing else in it: no local variable can be lost to longjmp.
static bool parse_guarded(Parser *p) {
    if (setjmp(p->failed)) return false;
    parse(p);
    return true;
}

WasmModule *wasm_parse(const u8 *bytes, usize len, char *error, usize error_cap) {
    if (error && error_cap) error[0] = 0;
    if (len > MAX_MODULE) {
        if (error) snprintf(error, error_cap, "the module is larger than 64 MiB");
        return NULL;
    }
    Parser *p = calloc(1, sizeof *p);
    ASSERT(p);
    Arena *arena = arena_new(0);
    WasmModule *m = arena_alloc(arena, WasmModule);
    m->arena = arena;
    p->m = m;
    p->error = error;
    p->error_cap = error_cap;
    p->start = p->p = bytes;
    p->end = len ? bytes + len : bytes; // no bytes may come as a null pointer
    bool ok = parse_guarded(p);
    array_free(&p->opds);
    array_free(&p->ctrls);
    array_free(&p->code);
    array_free(&p->locals);
    array_free(&p->labels);
    free(p);
    if (!ok) {
        arena_free(arena);
        return NULL;
    }
    return m;
}

void wasm_module_free(WasmModule *module) {
    if (module) arena_free(module->arena);
}

// --- instances ------------------------------------------------------------------

typedef struct Frame {
    const Func *func; // the caller, and where it goes on
    u32 pc, fp;
} Frame;

struct WasmInstance {
    const WasmModule *module;
    WasmLimits limits;
    void *user;
    WasmHostFn *host; // one per import
    u8 *memory;
    u64 mem_len;
    u32 mem_pages, mem_max;
    u64 *globals;
    u32 *table;
    u32 table_len;
    bool *dropped; // data segments
    u64 *stack;
    Frame *frames;
    u32 depth;
    u64 fuel;
    bool running;
    // A host function answered WASM_SUSPENDED: where its caller goes on.
    bool suspended;
    Frame parked;
    u32 parked_sp, parked_callee;
    u32 result_count; // what the call that is under way returns
};

const char *wasm_trap_name(WasmTrap trap) {
    static const char *const names[] = {"no error",
                                        "unreachable code was reached",
                                        "memory access out of bounds",
                                        "division by zero",
                                        "integer overflow",
                                        "invalid conversion to an integer",
                                        "call through an empty table entry",
                                        "indirect call of the wrong type",
                                        "stack exhausted",
                                        "it ran for too long",
                                        "a request to the editor was refused",
                                        "no such function",
                                        "suspended"};
    return (usize)trap < ARRAY_LEN(names) ? names[trap] : "unknown";
}

WasmLimits wasm_default_limits(void) {
    return (WasmLimits){.max_pages = 256,
                        .max_table = 65536,
                        .max_depth = 500,
                        .max_values = 65536,
                        .fuel = 100000000};
}

static bool signature_matches(const FuncType *t, const char *sig) {
    static const char letters[] = "iIfF";
    static const u8 types[] = {T_I32, T_I64, T_F32, T_F64};
    u32 n = 0;
    const char *s = sig;
    for (; *s && *s != ':'; s++, n++) {
        const char *at = strchr(letters, *s);
        if (!at || n >= t->nparams || t->params[n] != types[at - letters]) return false;
    }
    if (n != t->nparams || *s != ':') return false;
    s++;
    if (!*s) return t->nresults == 0;
    const char *at = strchr(letters, *s);
    return at && !s[1] && t->nresults == 1 && t->results[0] == types[at - letters];
}

static WasmTrap execute(WasmInstance *in, u32 func, u32 sp, const u64 *resumed);

WasmInstance *wasm_instantiate(const WasmModule *m, const WasmImport *imports, u32 count,
                               void *user, const WasmLimits *limits, char *error, usize error_cap) {
    char unused[1];
    if (!error) error = unused, error_cap = sizeof unused;
    error[0] = 0;
    WasmInstance *in = calloc(1, sizeof *in);
    ASSERT(in);
    in->module = m;
    in->limits = limits ? *limits : wasm_default_limits();
    in->limits.max_values = MAX(in->limits.max_values, 2 * MAX_PARAMS);
    in->limits.max_depth = MAX(in->limits.max_depth, 1);
    in->user = user;
    in->fuel = in->limits.fuel;

    in->host = calloc(MAX(m->import_count, 1), sizeof *in->host);
    ASSERT(in->host);
    for (u32 i = 0; i < m->import_count; i++) {
        const ImportDef *d = &m->imports[i];
        for (u32 k = 0; k < count && !in->host[i]; k++) {
            if (!str_eq(d->module, str_from_cstr(imports[k].module)) ||
                !str_eq(d->name, str_from_cstr(imports[k].name)))
                continue;
            if (!signature_matches(&m->types[m->func_types[i]], imports[k].signature)) {
                snprintf(error, error_cap, "the import %.*s.%.*s has another type here",
                         STR_ARG(d->module), STR_ARG(d->name));
                goto failed;
            }
            in->host[i] = imports[k].fn;
        }
        if (!in->host[i]) {
            snprintf(error, error_cap, "nothing provides the import %.*s.%.*s",
                     (int)MIN(d->module.len, 60), d->module.ptr, (int)MIN(d->name.len, 60),
                     d->name.ptr);
            goto failed;
        }
    }

    in->globals = calloc(MAX(m->global_count, 1), sizeof(u64));
    in->dropped = calloc(MAX(m->data_count, 1), sizeof(bool));
    in->stack = malloc((usize)in->limits.max_values * sizeof(u64));
    in->frames = malloc((usize)in->limits.max_depth * sizeof(Frame));
    ASSERT(in->globals && in->dropped && in->stack && in->frames);
    for (u32 i = 0; i < m->global_count; i++) in->globals[i] = m->globals[i].init;

    if (m->has_table) {
        if (m->table_min > in->limits.max_table) {
            snprintf(error, error_cap, "the table is larger than allowed");
            goto failed;
        }
        in->table_len = m->table_min;
        in->table = malloc(MAX(in->table_len, 1) * sizeof(u32));
        ASSERT(in->table);
        memset(in->table, 0xFF, in->table_len * sizeof(u32));
    }
    for (u32 i = 0; i < m->elem_count; i++) {
        const Elem *e = &m->elems[i];
        if ((u64)e->offset + e->count > in->table_len) {
            snprintf(error, error_cap, "an element segment does not fit in the table");
            goto failed;
        }
        if (e->count) memcpy(in->table + e->offset, e->funcs, e->count * sizeof(u32));
    }

    if (m->has_memory) {
        if (m->mem_min > in->limits.max_pages) {
            snprintf(error, error_cap, "it needs %u pages of memory, more than the %u allowed",
                     m->mem_min, in->limits.max_pages);
            goto failed;
        }
        in->mem_pages = m->mem_min;
        in->mem_max = MIN(m->mem_max, in->limits.max_pages);
        in->mem_len = (u64)in->mem_pages * WASM_PAGE;
        in->memory = calloc(MAX(in->mem_len, 1), 1);
        ASSERT(in->memory);
    }
    for (u32 i = 0; i < m->data_count; i++) {
        const Data *d = &m->datas[i];
        if (d->passive) continue;
        if ((u64)d->offset + d->len > in->mem_len) {
            snprintf(error, error_cap, "a data segment does not fit in the memory");
            goto failed;
        }
        if (d->len) memcpy(in->memory + d->offset, d->bytes, d->len);
        in->dropped[i] = true; // an active segment is used once
    }

    if (m->has_start) {
        in->running = true;
        WasmTrap trap = execute(in, m->start, 0, NULL);
        in->running = false;
        // Nobody could resume a start function: the instance does not exist yet.
        if (trap) {
            snprintf(error, error_cap, "its start function failed: %s", wasm_trap_name(trap));
            goto failed;
        }
    }
    return in;
failed:
    wasm_instance_free(in);
    return NULL;
}

void wasm_instance_free(WasmInstance *in) {
    if (!in) return;
    free(in->host);
    free(in->memory);
    free(in->globals);
    free(in->table);
    free(in->dropped);
    free(in->stack);
    free(in->frames);
    free(in);
}

static const Export *find_export(const WasmModule *m, Str name) {
    for (u32 i = 0; i < m->export_count; i++)
        if (m->exports[i].kind == 0 && str_eq(m->exports[i].name, name)) return &m->exports[i];
    return NULL;
}

bool wasm_exports(const WasmModule *m, Str name, u32 *params, u32 *results) {
    const Export *e = find_export(m, name);
    if (!e) return false;
    const FuncType *t = &m->types[m->func_types[e->index]];
    if (params) *params = t->nparams;
    if (results) *results = t->nresults;
    return true;
}

// Runs until the function returns, traps, or a host function suspends it.
static WasmTrap run_until_parked(WasmInstance *in, u32 callee, u32 sp, const u64 *resumed,
                                 u64 *results) {
    in->running = true;
    in->suspended = false;
    WasmTrap trap = execute(in, callee, sp, resumed);
    in->running = false;
    in->suspended = trap == WASM_SUSPENDED;
    if (trap) return trap;
    for (u32 i = 0; i < in->result_count; i++) results[i] = in->stack[i];
    return WASM_OK;
}

WasmTrap wasm_call(WasmInstance *in, Str name, const u64 *args, u32 arg_count, u64 *results,
                   u32 result_count) {
    const Export *e = find_export(in->module, name);
    if (!e || in->running || in->suspended) return WASM_TRAP_CALL;
    const FuncType *t = &in->module->types[in->module->func_types[e->index]];
    if (t->nparams != arg_count || t->nresults != result_count) return WASM_TRAP_CALL;
    for (u32 i = 0; i < arg_count; i++) {
        // An i32 or f32 occupies the low half of its slot.
        bool narrow = t->params[i] == T_I32 || t->params[i] == T_F32;
        in->stack[i] = narrow ? (u32)args[i] : args[i];
    }
    in->result_count = result_count;
    return run_until_parked(in, e->index, arg_count, NULL, results);
}

WasmTrap wasm_resume(WasmInstance *in, u64 result, u64 *results) {
    if (!in->suspended || in->running) return WASM_TRAP_CALL;
    return run_until_parked(in, 0, 0, &result, results);
}

bool wasm_suspended(const WasmInstance *in) {
    return in->suspended;
}

u8 *wasm_memory(WasmInstance *in, u32 addr, u32 len) {
    if ((u64)addr + len > in->mem_len) return NULL;
    return in->memory + addr;
}

u32 wasm_memory_pages(const WasmInstance *in) {
    return in->mem_pages;
}

void wasm_set_fuel(WasmInstance *in, u64 fuel) {
    in->fuel = fuel;
}

u64 wasm_fuel(const WasmInstance *in) {
    return in->fuel;
}

// --- running --------------------------------------------------------------------

static inline f32 as_f32(u64 slot) {
    u32 bits = (u32)slot;
    f32 f;
    memcpy(&f, &bits, 4);
    return f;
}
static inline f64 as_f64(u64 slot) {
    f64 f;
    memcpy(&f, &slot, 8);
    return f;
}
static inline u64 of_f32(f32 f) {
    u32 bits;
    memcpy(&bits, &f, 4);
    return bits;
}
static inline u64 of_f64(f64 f) {
    u64 bits;
    memcpy(&bits, &f, 8);
    return bits;
}

// min and max as WebAssembly defines them: a NaN wins, and -0 is below +0.
static f64 wasm_min(f64 a, f64 b) {
    if (a != a || b != b) return (f64)NAN;
    if (a == 0 && b == 0) return signbit(a) ? a : b;
    return a < b ? a : b;
}
static f64 wasm_max(f64 a, f64 b) {
    if (a != a || b != b) return (f64)NAN;
    if (a == 0 && b == 0) return signbit(a) ? b : a;
    return a > b ? a : b;
}

// A float to an integer, toward zero. kind: 0 i32 signed, 1 i32 unsigned,
// 2 i64 signed, 3 i64 unsigned. Out of range it traps, or with `saturate`
// gives the nearest end of the range (0 for a NaN).
static WasmTrap to_integer(f64 d, u32 kind, bool saturate, u64 *out) {
    static const f64 low[] = {-2147483649.0, -1.0, -9223372036854777856.0, -1.0};
    static const f64 high[] = {2147483648.0, 4294967296.0, 9223372036854775808.0,
                               18446744073709551616.0};
    static const u64 least[] = {0x80000000u, 0, 0x8000000000000000ull, 0};
    static const u64 most[] = {0x7FFFFFFFu, 0xFFFFFFFFu, 0x7FFFFFFFFFFFFFFFull,
                               0xFFFFFFFFFFFFFFFFull};
    if (d != d) {
        *out = 0;
        return saturate ? WASM_OK : WASM_TRAP_CONVERSION;
    }
    // The lower bounds are the largest values below the range: excluded.
    if (!(d > low[kind])) {
        *out = least[kind];
        return saturate ? WASM_OK : WASM_TRAP_OVERFLOW;
    }
    if (!(d < high[kind])) {
        *out = most[kind];
        return saturate ? WASM_OK : WASM_TRAP_OVERFLOW;
    }
    switch (kind) {
    case 0:
        *out = (u32)(i32)d;
        break;
    case 1:
        *out = (u32)d;
        break;
    case 2:
        *out = (u64)(i64)d;
        break;
    default:
        *out = (u64)d;
    }
    return WASM_OK;
}

// Runs function `func` with its arguments in stack[0, sp). Its results end
// up at the bottom of the stack.
// `resumed` is NULL for a call from outside; otherwise the run goes on from
// the host function that suspended it, which returns *resumed.
static WasmTrap execute(WasmInstance *in, u32 callee, u32 sp, const u64 *resumed) {
    const WasmModule *m = in->module;
    u64 *const stack = in->stack;
    u8 *mem = in->memory;
    u64 mem_len = in->mem_len;
    u64 fuel = in->fuel;
    const Func *f = NULL;
    const Instr *code = NULL;
    u32 pc = 0, fp = 0;
    WasmTrap trap = WASM_OK;
    const FuncType *host_type = NULL;
    u64 result = 0;
    if (resumed) {
        f = in->parked.func;
        code = f ? f->code : NULL;
        pc = in->parked.pc;
        fp = in->parked.fp;
        sp = in->parked_sp;
        callee = in->parked_callee;
        host_type = &m->types[m->func_types[callee]];
        result = *resumed;
    } else {
        in->depth = 0;
    }

#define TRAP(t)                                                                                    \
    do {                                                                                           \
        trap = (t);                                                                                \
        goto done;                                                                                 \
    } while (0)
#define I32_BIN(expr)                                                                              \
    {                                                                                              \
        u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];                                          \
        stack[sp - 1] = (u32)(expr);                                                               \
        break;                                                                                     \
    }
#define I64_BIN(expr)                                                                              \
    {                                                                                              \
        u64 y = stack[--sp], x = stack[sp - 1];                                                    \
        stack[sp - 1] = (u64)(expr);                                                               \
        break;                                                                                     \
    }
#define F32_CMP(expr)                                                                              \
    {                                                                                              \
        f32 y = as_f32(stack[--sp]), x = as_f32(stack[sp - 1]);                                    \
        stack[sp - 1] = (expr) ? 1 : 0;                                                            \
        break;                                                                                     \
    }
#define F64_CMP(expr)                                                                              \
    {                                                                                              \
        f64 y = as_f64(stack[--sp]), x = as_f64(stack[sp - 1]);                                    \
        stack[sp - 1] = (expr) ? 1 : 0;                                                            \
        break;                                                                                     \
    }
#define F32_BIN(expr)                                                                              \
    {                                                                                              \
        f32 y = as_f32(stack[--sp]), x = as_f32(stack[sp - 1]);                                    \
        stack[sp - 1] = of_f32((f32)(expr));                                                       \
        break;                                                                                     \
    }
#define F64_BIN(expr)                                                                              \
    {                                                                                              \
        f64 y = as_f64(stack[--sp]), x = as_f64(stack[sp - 1]);                                    \
        stack[sp - 1] = of_f64(expr);                                                              \
        break;                                                                                     \
    }
#define F32_UN(expr)                                                                               \
    {                                                                                              \
        f32 x = as_f32(stack[sp - 1]);                                                             \
        stack[sp - 1] = of_f32((f32)(expr));                                                       \
        break;                                                                                     \
    }
#define F64_UN(expr)                                                                               \
    {                                                                                              \
        f64 x = as_f64(stack[sp - 1]);                                                             \
        stack[sp - 1] = of_f64(expr);                                                              \
        break;                                                                                     \
    }
#define LOAD(T, expr)                                                                              \
    {                                                                                              \
        u64 ea = (u32)stack[sp - 1] + ins->imm;                                                    \
        if (ea + sizeof(T) > mem_len) TRAP(WASM_TRAP_MEMORY);                                      \
        T v;                                                                                       \
        memcpy(&v, mem + ea, sizeof(T));                                                           \
        stack[sp - 1] = (expr);                                                                    \
        break;                                                                                     \
    }
#define STORE(T)                                                                                   \
    {                                                                                              \
        T v = (T)stack[--sp];                                                                      \
        u64 ea = (u32)stack[--sp] + ins->imm;                                                      \
        if (ea + sizeof(T) > mem_len) TRAP(WASM_TRAP_MEMORY);                                      \
        memcpy(mem + ea, &v, sizeof(T));                                                           \
        break;                                                                                     \
    }
#define TRUNC(value, kind, saturate)                                                               \
    {                                                                                              \
        u64 out;                                                                                   \
        WasmTrap t = to_integer((value), (kind), (saturate), &out);                                \
        if (t) TRAP(t);                                                                            \
        stack[sp - 1] = out;                                                                       \
        break;                                                                                     \
    }

    if (resumed) goto host_returned;
call:
    if (callee < m->import_count) {
        host_type = &m->types[m->func_types[callee]];
        result = 0;
        in->fuel = fuel;
        trap = in->host[callee](in, in->user, &stack[sp - host_type->nparams], &result);
        fuel = in->fuel;
        if (trap == WASM_SUSPENDED) {
            in->parked = (Frame){f, pc, fp};
            in->parked_sp = sp;
            in->parked_callee = callee;
        }
        if (trap) goto done;
    host_returned:
        sp -= host_type->nparams;
        if (host_type->nresults)
            stack[sp++] = host_type->results[0] == T_I32 || host_type->results[0] == T_F32
                              ? (u32)result
                              : result;
        if (in->depth == 0) goto done; // an import called from outside
    } else {
        const Func *next = &m->funcs[callee - m->import_count];
        if (in->depth >= in->limits.max_depth) TRAP(WASM_TRAP_STACK);
        u32 base = sp - next->nparams;
        if ((u64)base + next->nlocals + next->max_height > in->limits.max_values)
            TRAP(WASM_TRAP_STACK);
        in->frames[in->depth++] = (Frame){f, pc, fp};
        f = next;
        code = f->code;
        pc = 0;
        fp = base;
        memset(&stack[sp], 0, (usize)(f->nlocals - f->nparams) * sizeof(u64));
        sp = fp + f->nlocals;
    }

    for (;;) {
        if (fuel == 0) TRAP(WASM_TRAP_FUEL);
        fuel--;
        const Instr *ins = &code[pc++];
        switch (ins->op) {
        case OP_UNREACHABLE:
            TRAP(WASM_TRAP_UNREACHABLE);
        case OP_BR_UNLESS:
            if (!(u32)stack[--sp]) pc = ins->a;
            break;
        case OP_JUMP:
            pc = ins->a;
            break;
        case OP_BR_IF:
            if (!(u32)stack[--sp]) break;
            goto branch;
        case OP_BR_TABLE: {
            u32 index = (u32)stack[--sp];
            ins = &code[pc + MIN(index, ins->a)];
            goto branch;
        }
        case OP_BR:
        branch:
            {
                u32 arity = (u32)(ins->imm >> 32), to = fp + (u32)ins->imm;
                if (arity && sp - arity != to)
                    memmove(&stack[to], &stack[sp - arity], arity * sizeof(u64));
                sp = to + arity;
                pc = ins->a;
                break;
            }
        case OP_RETURN: {
            u32 n = f->nresults;
            if (n && sp - n != fp) memmove(&stack[fp], &stack[sp - n], n * sizeof(u64));
            sp = fp + n;
            Frame caller = in->frames[--in->depth];
            if (in->depth == 0) goto done;
            f = caller.func;
            code = f->code;
            pc = caller.pc;
            fp = caller.fp;
            break;
        }
        case OP_CALL:
            callee = ins->a;
            goto call;
        case OP_CALL_INDIRECT: {
            u32 index = (u32)stack[--sp];
            if (index >= in->table_len || in->table[index] == UINT32_MAX) TRAP(WASM_TRAP_TABLE);
            callee = in->table[index];
            if (m->types[m->func_types[callee]].canon != ins->a) TRAP(WASM_TRAP_SIGNATURE);
            goto call;
        }
        case OP_DROP:
            sp--;
            break;
        case OP_SELECT: {
            u32 cond = (u32)stack[--sp];
            sp--;
            if (!cond) stack[sp - 1] = stack[sp];
            break;
        }
        case OP_LOCAL_GET:
            stack[sp++] = stack[fp + ins->a];
            break;
        case OP_LOCAL_SET:
            stack[fp + ins->a] = stack[--sp];
            break;
        case OP_LOCAL_TEE:
            stack[fp + ins->a] = stack[sp - 1];
            break;
        case OP_GLOBAL_GET:
            stack[sp++] = in->globals[ins->a];
            break;
        case OP_GLOBAL_SET:
            in->globals[ins->a] = stack[--sp];
            break;

        case 0x28:
            LOAD(u32, v)
        case 0x29:
            LOAD(u64, v)
        case 0x2A:
            LOAD(u32, v)
        case 0x2B:
            LOAD(u64, v)
        case 0x2C:
            LOAD(i8, (u32)(i32)v)
        case 0x2D:
            LOAD(u8, v)
        case 0x2E:
            LOAD(i16, (u32)(i32)v)
        case 0x2F:
            LOAD(u16, v)
        case 0x30:
            LOAD(i8, (u64)(i64)v)
        case 0x31:
            LOAD(u8, v)
        case 0x32:
            LOAD(i16, (u64)(i64)v)
        case 0x33:
            LOAD(u16, v)
        case 0x34:
            LOAD(i32, (u64)(i64)v)
        case 0x35:
            LOAD(u32, v)
        case 0x36:
            STORE(u32)
        case 0x37:
            STORE(u64)
        case 0x38:
            STORE(u32)
        case 0x39:
            STORE(u64)
        case 0x3A:
            STORE(u8)
        case 0x3B:
            STORE(u16)
        case 0x3C:
            STORE(u8)
        case 0x3D:
            STORE(u16)
        case 0x3E:
            STORE(u32)
        case OP_MEMORY_SIZE:
            stack[sp++] = in->mem_pages;
            break;
        case OP_MEMORY_GROW: {
            u32 delta = (u32)stack[sp - 1];
            if ((u64)in->mem_pages + delta > in->mem_max) {
                stack[sp - 1] = UINT32_MAX;
                break;
            }
            stack[sp - 1] = in->mem_pages;
            if (!delta) break;
            u64 grown = (u64)(in->mem_pages + delta) * WASM_PAGE;
            mem = realloc(mem, grown);
            ASSERT(mem);
            memset(mem + mem_len, 0, grown - mem_len);
            in->memory = mem;
            in->mem_len = mem_len = grown;
            in->mem_pages += delta;
            break;
        }
        case OP_I32_CONST:
        case OP_I64_CONST:
        case OP_F32_CONST:
        case OP_F64_CONST:
            stack[sp++] = ins->imm;
            break;

        case 0x45:
            stack[sp - 1] = (u32)stack[sp - 1] == 0;
            break;
        case 0x46:
            I32_BIN(x == y)
        case 0x47:
            I32_BIN(x != y)
        case 0x48:
            I32_BIN((i32)x < (i32)y)
        case 0x49:
            I32_BIN(x < y)
        case 0x4A:
            I32_BIN((i32)x > (i32)y)
        case 0x4B:
            I32_BIN(x > y)
        case 0x4C:
            I32_BIN((i32)x <= (i32)y)
        case 0x4D:
            I32_BIN(x <= y)
        case 0x4E:
            I32_BIN((i32)x >= (i32)y)
        case 0x4F:
            I32_BIN(x >= y)
        case 0x50:
            stack[sp - 1] = stack[sp - 1] == 0;
            break;
        case 0x51:
            I64_BIN(x == y)
        case 0x52:
            I64_BIN(x != y)
        case 0x53:
            I64_BIN((i64)x < (i64)y)
        case 0x54:
            I64_BIN(x < y)
        case 0x55:
            I64_BIN((i64)x > (i64)y)
        case 0x56:
            I64_BIN(x > y)
        case 0x57:
            I64_BIN((i64)x <= (i64)y)
        case 0x58:
            I64_BIN(x <= y)
        case 0x59:
            I64_BIN((i64)x >= (i64)y)
        case 0x5A:
            I64_BIN(x >= y)
        case 0x5B:
            F32_CMP(x == y)
        case 0x5C:
            F32_CMP(x != y)
        case 0x5D:
            F32_CMP(x < y)
        case 0x5E:
            F32_CMP(x > y)
        case 0x5F:
            F32_CMP(x <= y)
        case 0x60:
            F32_CMP(x >= y)
        case 0x61:
            F64_CMP(x == y)
        case 0x62:
            F64_CMP(x != y)
        case 0x63:
            F64_CMP(x < y)
        case 0x64:
            F64_CMP(x > y)
        case 0x65:
            F64_CMP(x <= y)
        case 0x66:
            F64_CMP(x >= y)

        case 0x67: {
            u32 x = (u32)stack[sp - 1];
            stack[sp - 1] = x ? (u32)__builtin_clz(x) : 32;
            break;
        }
        case 0x68: {
            u32 x = (u32)stack[sp - 1];
            stack[sp - 1] = x ? (u32)__builtin_ctz(x) : 32;
            break;
        }
        case 0x69:
            stack[sp - 1] = (u32)__builtin_popcount((u32)stack[sp - 1]);
            break;
        case 0x6A:
            I32_BIN(x + y)
        case 0x6B:
            I32_BIN(x - y)
        case 0x6C:
            I32_BIN(x * y)
        case 0x6D: {
            u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            if (x == 0x80000000u && y == UINT32_MAX) TRAP(WASM_TRAP_OVERFLOW);
            stack[sp - 1] = (u32)((i32)x / (i32)y);
            break;
        }
        case 0x6E: {
            u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = x / y;
            break;
        }
        case 0x6F: {
            u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = y == UINT32_MAX ? 0 : (u32)((i32)x % (i32)y);
            break;
        }
        case 0x70: {
            u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = x % y;
            break;
        }
        case 0x71:
            I32_BIN(x & y)
        case 0x72:
            I32_BIN(x | y)
        case 0x73:
            I32_BIN(x ^ y)
        case 0x74:
            I32_BIN(x << (y & 31))
        case 0x75:
            I32_BIN((i32)x >> (y & 31))
        case 0x76:
            I32_BIN(x >> (y & 31))
        case 0x77:
            I32_BIN((x << (y & 31)) | (x >> ((32 - (y & 31)) & 31)))
        case 0x78:
            I32_BIN((x >> (y & 31)) | (x << ((32 - (y & 31)) & 31)))

        case 0x79: {
            u64 x = stack[sp - 1];
            stack[sp - 1] = x ? (u64)__builtin_clzll(x) : 64;
            break;
        }
        case 0x7A: {
            u64 x = stack[sp - 1];
            stack[sp - 1] = x ? (u64)__builtin_ctzll(x) : 64;
            break;
        }
        case 0x7B:
            stack[sp - 1] = (u64)__builtin_popcountll(stack[sp - 1]);
            break;
        case 0x7C:
            I64_BIN(x + y)
        case 0x7D:
            I64_BIN(x - y)
        case 0x7E:
            I64_BIN(x * y)
        case 0x7F: {
            u64 y = stack[--sp], x = stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            if (x == 0x8000000000000000ull && y == UINT64_MAX) TRAP(WASM_TRAP_OVERFLOW);
            stack[sp - 1] = (u64)((i64)x / (i64)y);
            break;
        }
        case 0x80: {
            u64 y = stack[--sp], x = stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = x / y;
            break;
        }
        case 0x81: {
            u64 y = stack[--sp], x = stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = y == UINT64_MAX ? 0 : (u64)((i64)x % (i64)y);
            break;
        }
        case 0x82: {
            u64 y = stack[--sp], x = stack[sp - 1];
            if (!y) TRAP(WASM_TRAP_DIVIDE);
            stack[sp - 1] = x % y;
            break;
        }
        case 0x83:
            I64_BIN(x & y)
        case 0x84:
            I64_BIN(x | y)
        case 0x85:
            I64_BIN(x ^ y)
        case 0x86:
            I64_BIN(x << (y & 63))
        case 0x87:
            I64_BIN((i64)x >> (y & 63))
        case 0x88:
            I64_BIN(x >> (y & 63))
        case 0x89:
            I64_BIN((x << (y & 63)) | (x >> ((64 - (y & 63)) & 63)))
        case 0x8A:
            I64_BIN((x >> (y & 63)) | (x << ((64 - (y & 63)) & 63)))

        // abs, neg and copysign work on the bits: they keep a NaN as it is.
        case 0x8B:
            stack[sp - 1] &= 0x7FFFFFFFu;
            break;
        case 0x8C:
            stack[sp - 1] ^= 0x80000000u;
            break;
        case 0x8D:
            F32_UN(ceilf(x))
        case 0x8E:
            F32_UN(floorf(x))
        case 0x8F:
            F32_UN(truncf(x))
        case 0x90:
            F32_UN(rintf(x))
        case 0x91:
            F32_UN(sqrtf(x))
        case 0x92:
            F32_BIN(x + y)
        case 0x93:
            F32_BIN(x - y)
        case 0x94:
            F32_BIN(x * y)
        case 0x95:
            F32_BIN(x / y)
        case 0x96:
            F32_BIN(wasm_min(x, y))
        case 0x97:
            F32_BIN(wasm_max(x, y))
        case 0x98: {
            u32 y = (u32)stack[--sp], x = (u32)stack[sp - 1];
            stack[sp - 1] = (x & 0x7FFFFFFFu) | (y & 0x80000000u);
            break;
        }
        case 0x99:
            stack[sp - 1] &= 0x7FFFFFFFFFFFFFFFull;
            break;
        case 0x9A:
            stack[sp - 1] ^= 0x8000000000000000ull;
            break;
        case 0x9B:
            F64_UN(ceil(x))
        case 0x9C:
            F64_UN(floor(x))
        case 0x9D:
            F64_UN(trunc(x))
        case 0x9E:
            F64_UN(rint(x))
        case 0x9F:
            F64_UN(sqrt(x))
        case 0xA0:
            F64_BIN(x + y)
        case 0xA1:
            F64_BIN(x - y)
        case 0xA2:
            F64_BIN(x * y)
        case 0xA3:
            F64_BIN(x / y)
        case 0xA4:
            F64_BIN(wasm_min(x, y))
        case 0xA5:
            F64_BIN(wasm_max(x, y))
        case 0xA6: {
            u64 y = stack[--sp], x = stack[sp - 1];
            stack[sp - 1] = (x & 0x7FFFFFFFFFFFFFFFull) | (y & 0x8000000000000000ull);
            break;
        }

        case 0xA7:
            stack[sp - 1] = (u32)stack[sp - 1];
            break;
        case 0xA8:
            TRUNC(as_f32(stack[sp - 1]), 0, false)
        case 0xA9:
            TRUNC(as_f32(stack[sp - 1]), 1, false)
        case 0xAA:
            TRUNC(as_f64(stack[sp - 1]), 0, false)
        case 0xAB:
            TRUNC(as_f64(stack[sp - 1]), 1, false)
        case 0xAC:
            stack[sp - 1] = (u64)(i64)(i32)(u32)stack[sp - 1];
            break;
        case 0xAD:
            stack[sp - 1] = (u32)stack[sp - 1];
            break;
        case 0xAE:
            TRUNC(as_f32(stack[sp - 1]), 2, false)
        case 0xAF:
            TRUNC(as_f32(stack[sp - 1]), 3, false)
        case 0xB0:
            TRUNC(as_f64(stack[sp - 1]), 2, false)
        case 0xB1:
            TRUNC(as_f64(stack[sp - 1]), 3, false)
        case 0xB2:
            stack[sp - 1] = of_f32((f32)(i32)(u32)stack[sp - 1]);
            break;
        case 0xB3:
            stack[sp - 1] = of_f32((f32)(u32)stack[sp - 1]);
            break;
        case 0xB4:
            stack[sp - 1] = of_f32((f32)(i64)stack[sp - 1]);
            break;
        case 0xB5:
            stack[sp - 1] = of_f32((f32)stack[sp - 1]);
            break;
        case 0xB6:
            stack[sp - 1] = of_f32((f32)as_f64(stack[sp - 1]));
            break;
        case 0xB7:
            stack[sp - 1] = of_f64((f64)(i32)(u32)stack[sp - 1]);
            break;
        case 0xB8:
            stack[sp - 1] = of_f64((f64)(u32)stack[sp - 1]);
            break;
        case 0xB9:
            stack[sp - 1] = of_f64((f64)(i64)stack[sp - 1]);
            break;
        case 0xBA:
            stack[sp - 1] = of_f64((f64)stack[sp - 1]);
            break;
        case 0xBB:
            stack[sp - 1] = of_f64((f64)as_f32(stack[sp - 1]));
            break;
        case 0xBC: // the reinterpretations: a slot already holds the bits
        case 0xBE:
            stack[sp - 1] = (u32)stack[sp - 1];
            break;
        case 0xBD:
        case 0xBF:
            break;
        case 0xC0:
            stack[sp - 1] = (u32)(i32)(i8)stack[sp - 1];
            break;
        case 0xC1:
            stack[sp - 1] = (u32)(i32)(i16)stack[sp - 1];
            break;
        case 0xC2:
            stack[sp - 1] = (u64)(i64)(i8)stack[sp - 1];
            break;
        case 0xC3:
            stack[sp - 1] = (u64)(i64)(i16)stack[sp - 1];
            break;
        case 0xC4:
            stack[sp - 1] = (u64)(i64)(i32)stack[sp - 1];
            break;

        case OP_FC + 0:
            TRUNC(as_f32(stack[sp - 1]), 0, true)
        case OP_FC + 1:
            TRUNC(as_f32(stack[sp - 1]), 1, true)
        case OP_FC + 2:
            TRUNC(as_f64(stack[sp - 1]), 0, true)
        case OP_FC + 3:
            TRUNC(as_f64(stack[sp - 1]), 1, true)
        case OP_FC + 4:
            TRUNC(as_f32(stack[sp - 1]), 2, true)
        case OP_FC + 5:
            TRUNC(as_f32(stack[sp - 1]), 3, true)
        case OP_FC + 6:
            TRUNC(as_f64(stack[sp - 1]), 2, true)
        case OP_FC + 7:
            TRUNC(as_f64(stack[sp - 1]), 3, true)
        case OP_MEMORY_INIT:
        case OP_MEMORY_COPY:
        case OP_MEMORY_FILL: {
            u32 n = (u32)stack[sp - 1], from = (u32)stack[sp - 2], to = (u32)stack[sp - 3];
            sp -= 3;
            // Large moves cost what they are worth, or a loop of them would
            // outlast the fuel by hours.
            u64 cost = n / 16;
            if (fuel < cost) TRAP(WASM_TRAP_FUEL);
            fuel -= cost;
            if ((u64)to + n > mem_len) TRAP(WASM_TRAP_MEMORY);
            if (ins->op == OP_MEMORY_FILL) {
                if (n) memset(mem + to, (int)(from & 0xFF), n);
            } else if (ins->op == OP_MEMORY_COPY) {
                if ((u64)from + n > mem_len) TRAP(WASM_TRAP_MEMORY);
                if (n) memmove(mem + to, mem + from, n);
            } else {
                const Data *d = &m->datas[ins->a];
                u32 len = in->dropped[ins->a] ? 0 : d->len;
                if ((u64)from + n > len) TRAP(WASM_TRAP_MEMORY);
                if (n) memcpy(mem + to, d->bytes + from, n);
            }
            break;
        }
        case OP_DATA_DROP:
            in->dropped[ins->a] = true;
            break;
        default:
            ASSERT(!"an instruction the validator let through");
        }
    }
done:
    in->fuel = fuel;
    return trap;
}
