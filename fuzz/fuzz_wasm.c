// WebAssembly modules, extension manifests and registry indexes on arbitrary bytes.
//
// Random bytes almost never get past the header of a module, so the input is
// used three ways: as a module as it is; as choices that assemble a module
// which is valid by construction (it must be accepted, and then run the same
// way twice, within its limits, also as a command of an extension against a
// host that checks what it is asked to change); and as damage done to that
// valid module, which the validator must either refuse or make safe to run.
#include "base/arena.h"
#include "base/utf8.h"
#include "ext/extension.h"
#include "ext/registry.h"
#include "ext/wasm.h"
#include "wasm_build.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct Gen {
    const u8 *data;
    usize size, at;
    ByteBuf code;
    char stack[48]; // the types the validator will see: i I f F
    u32 sp;
    u32 base[12]; // of each open block
    u8 kind[12];  // 0 block, 1 loop, 2 if, 3 else
    u32 depth;
    const char *params, *results;
    u32 nparams;
} Gen;

// The function types of a generated module, by index.
static const char *const k_types[][2] = {
    {"", ""},    {"i", "i"},    {"ii", "i"},  {"I", "I"}, {"f", "f"}, {"F", "F"},
    {"iI", "F"}, {"iiii", "i"}, {"iii", "i"}, {"ii", ""}, {"", "i"},
};
enum { TYPE_COUNT = ARRAY_LEN(k_types), FIRST_OWN_TYPE = 0, OWN_TYPES = 7 };

// The imports: part of the command API, enough to reach every kind of argument.
static const struct {
    const char *name;
    u32 type;
} k_imports[] = {
    {"replace", 7},         {"text_read", 8}, {"message", 9}, {"text_len", 10},
    {"selection_start", 1}, {"path", 2},      {"log", 9},
};
enum { IMPORT_COUNT = ARRAY_LEN(k_imports) };

static u8 take(Gen *g) {
    return g->at < g->size ? g->data[g->at++] : 0;
}

static void op(Gen *g, u8 b) {
    wb_byte(&g->code, b);
}

static void push(Gen *g, char type) {
    g->stack[g->sp++] = type;
}

// Whether the top of the stack, above the current block's base, is `types`.
static bool has(const Gen *g, const char *types) {
    u32 n = (u32)strlen(types);
    if (g->sp < g->base[g->depth] + n) return false;
    return !memcmp(g->stack + g->sp - n, types, n);
}

static u32 available(const Gen *g) {
    return g->sp - g->base[g->depth];
}

static char top(const Gen *g) {
    return g->stack[g->sp - 1];
}

// The local of each type that every generated function has after its parameters.
static u32 local_of(const Gen *g, char type) {
    return g->nparams + (type == 'i' ? 0 : type == 'I' ? 1 : type == 'f' ? 2 : 3);
}

static void drop_to_base(Gen *g) {
    while (g->sp > g->base[g->depth]) op(g, 0x1A), g->sp--;
}

static void open_block(Gen *g, u8 opcode, u8 kind) {
    op(g, opcode);
    op(g, 0x40);
    g->depth++;
    g->base[g->depth] = g->sp;
    g->kind[g->depth] = kind;
}

static void close_block(Gen *g) {
    drop_to_base(g);
    op(g, 0x0B);
    g->depth--;
}

static void constant(Gen *g, char type) {
    if (type == 'i') {
        op(g, 0x41);
        wb_s64(&g->code, take(g) & 1 ? (i8)take(g) : (i32)(take(g) * 0x01010101u));
    } else if (type == 'I') {
        op(g, 0x42);
        wb_s64(&g->code, (i64)(take(g) * 0x0101010101010101ull) >> (take(g) & 63));
    } else {
        u8 bytes[8];
        for (int i = 0; i < 8; i++) bytes[i] = take(g);
        op(g, type == 'f' ? 0x43 : 0x44);
        wb_bytes(&g->code, bytes, type == 'f' ? 4 : 8);
    }
    push(g, type);
}

static void memarg(Gen *g) {
    op(g, 0);
    // Mostly near, sometimes far beyond the memory.
    wb_u32(&g->code, take(g) & 3 ? take(g) : take(g) * 0x01010101u);
}

static void numeric(Gen *g, u8 choice) {
    static const struct {
        char in, out;
        u8 first, last;
    } binary[] = {{'i', 'i', 0x6A, 0x78}, {'i', 'i', 0x46, 0x4F}, {'I', 'I', 0x7C, 0x8A},
                  {'I', 'i', 0x51, 0x5A}, {'f', 'f', 0x92, 0x98}, {'f', 'i', 0x5B, 0x60},
                  {'F', 'F', 0xA0, 0xA6}, {'F', 'i', 0x61, 0x66}},
      unary[] = {{'i', 'i', 0x45, 0x45}, {'i', 'i', 0x67, 0x69}, {'i', 'i', 0xC0, 0xC1},
                 {'I', 'i', 0x50, 0x50}, {'I', 'I', 0x79, 0x7B}, {'I', 'I', 0xC2, 0xC4},
                 {'f', 'f', 0x8B, 0x91}, {'F', 'F', 0x99, 0x9F}};
    // Conversions, from 0xA7: the type that goes in and the one that comes out.
    static const char conv[] = "IififiFiFiiIiIfIfIFIFIififIfIfFfiFiFIFIFfFfiFIifIF";
    if (!available(g)) return;
    char t = top(g);
    u8 pick = take(g);
    if (choice == 0 && available(g) >= 2 && g->stack[g->sp - 2] == t) {
        for (u32 i = 0; i < ARRAY_LEN(binary); i++) {
            u32 k = (pick + i) % ARRAY_LEN(binary);
            if (binary[k].in != t) continue;
            op(g, (u8)(binary[k].first + take(g) % (binary[k].last - binary[k].first + 1)));
            g->sp -= 2;
            push(g, binary[k].out);
            return;
        }
    } else if (choice == 1) {
        for (u32 i = 0; i < ARRAY_LEN(unary); i++) {
            u32 k = (pick + i) % ARRAY_LEN(unary);
            if (unary[k].in != t) continue;
            op(g, (u8)(unary[k].first + take(g) % (unary[k].last - unary[k].first + 1)));
            g->sp--;
            push(g, unary[k].out);
            return;
        }
    } else if (choice == 2) {
        for (u32 i = 0; i < 25; i++) {
            u32 k = (pick + i) % 25;
            if (conv[2 * k] != t) continue;
            op(g, (u8)(0xA7 + k));
            g->sp--;
            push(g, conv[2 * k + 1]);
            return;
        }
    } else if (t == 'f' || t == 'F') {
        // The saturating conversions.
        op(g, 0xFC);
        u8 sub = (u8)((t == 'F' ? 2 : 0) | (pick & 5));
        op(g, sub);
        g->sp--;
        push(g, sub & 4 ? 'I' : 'i');
    }
}

static void call(Gen *g, u32 func, u32 type) {
    const char *params = k_types[type][0], *results = k_types[type][1];
    if (!has(g, params)) return;
    op(g, 0x10);
    wb_u32(&g->code, func);
    g->sp -= (u32)strlen(params);
    if (*results) push(g, *results);
}

static void step(Gen *g, const u32 *func_types, u32 func_total) {
    u8 choice = take(g) % 30;
    if (g->sp > ARRAY_LEN(g->stack) - 4) choice = 6; // full: only make room
    switch (choice) {
    case 0:
    case 1:
        constant(g, 'i');
        break;
    case 2:
        constant(g, "IfF"[take(g) % 3]);
        break;
    case 3:
    case 4: {
        char type = "iIfF"[take(g) & 3];
        op(g, 0x20);
        // A parameter when there is one of that type, else the local.
        u32 index = local_of(g, type);
        for (u32 i = 0; i < g->nparams; i++)
            if (g->params[i] == type && (take(g) & 1)) index = i;
        wb_u32(&g->code, index);
        push(g, type);
        break;
    }
    case 5:
        if (!available(g)) break;
        if (take(g) & 1) {
            op(g, 0x21);
            wb_u32(&g->code, local_of(g, top(g)));
            g->sp--;
        } else {
            op(g, 0x22);
            wb_u32(&g->code, local_of(g, top(g)));
        }
        break;
    case 6:
        if (!available(g)) break;
        op(g, 0x1A);
        g->sp--;
        break;
    case 7:
    case 8:
    case 9:
        numeric(g, 0);
        break;
    case 10:
        numeric(g, 1);
        break;
    case 11:
        numeric(g, 2);
        break;
    case 12:
        numeric(g, 3);
        break;
    case 13: {
        static const char loads[] = "iIfFiiiiIIIIII";
        if (!has(g, "i")) break;
        u8 k = take(g) % 14;
        op(g, (u8)(0x28 + k));
        memarg(g);
        g->sp--;
        push(g, loads[k]);
        break;
    }
    case 14: {
        static const char stores[] = "iIfFiiIII";
        if (available(g) < 2 || g->stack[g->sp - 2] != 'i') break;
        u8 pick = take(g);
        for (u32 i = 0; i < 9; i++) {
            u32 k = (pick + i) % 9;
            if (stores[k] != top(g)) continue;
            op(g, (u8)(0x36 + k));
            memarg(g);
            g->sp -= 2;
            break;
        }
        break;
    }
    case 15:
        if (take(g) & 1) {
            op(g, 0x3F), op(g, 0);
            push(g, 'i');
        } else if (has(g, "i")) {
            op(g, 0x40), op(g, 0);
        }
        break;
    case 16:
        if (!has(g, "iii")) break;
        op(g, 0xFC);
        if (take(g) & 1)
            op(g, 0x0A), op(g, 0), op(g, 0);
        else
            op(g, 0x0B), op(g, 0);
        g->sp -= 3;
        break;
    case 17: {
        // Two globals: an i32 and an i64, both variable.
        u8 which = take(g) & 1;
        char type = which ? 'I' : 'i';
        if (take(g) & 1) {
            op(g, 0x23), op(g, which);
            push(g, type);
        } else if (available(g) && top(g) == type) {
            op(g, 0x24), op(g, which);
            g->sp--;
        }
        break;
    }
    case 18:
    case 19: {
        u32 func = take(g) % func_total;
        call(g, func, func_types[func]);
        break;
    }
    case 20: {
        // Through the table: the index is whatever is on top.
        u32 type = 1 + take(g) % (OWN_TYPES - 1);
        const char *params = k_types[type][0];
        u32 n = (u32)strlen(params);
        if (!has(g, "i") || available(g) < n + 1 || memcmp(g->stack + g->sp - 1 - n, params, n))
            break;
        op(g, 0x11);
        wb_u32(&g->code, type);
        op(g, 0);
        g->sp -= n + 1;
        push(g, *k_types[type][1]);
        break;
    }
    case 21:
    case 22:
        if (g->depth + 1 < ARRAY_LEN(g->base))
            open_block(g, choice == 21 ? 0x02 : 0x03, choice == 22);
        break;
    case 23:
        if (g->depth + 1 >= ARRAY_LEN(g->base) || !has(g, "i")) break;
        g->sp--;
        open_block(g, 0x04, 2);
        break;
    case 24:
        if (g->kind[g->depth] != 2 || !g->depth) break;
        drop_to_base(g);
        op(g, 0x05);
        g->kind[g->depth] = 3;
        break;
    case 25:
        if (g->depth) close_block(g);
        break;
    case 26:
        // To any open block: they all expect nothing.
        if (!g->depth || !has(g, "i")) break;
        op(g, 0x0D);
        wb_u32(&g->code, take(g) % g->depth);
        g->sp--;
        break;
    case 27: {
        // Something that does not fall through, then the end of the block:
        // what follows inside it could not be given a type we know.
        if (!g->depth) break;
        u8 what = take(g) % 4;
        if (what == 0) {
            op(g, 0x00);
        } else if (what == 1) {
            op(g, 0x0C);
            wb_u32(&g->code, take(g) % g->depth);
        } else if (what == 2 && has(g, "i")) {
            u32 n = take(g) % 4;
            op(g, 0x0E);
            wb_u32(&g->code, n);
            for (u32 i = 0; i <= n; i++) wb_u32(&g->code, take(g) % g->depth);
        } else if (!*g->results || (available(g) && top(g) == *g->results)) {
            op(g, 0x0F);
        } else {
            break;
        }
        g->sp = g->base[g->depth];
        op(g, 0x0B);
        g->depth--;
        break;
    }
    case 28:
        if (available(g) < 3 || top(g) != 'i' || g->stack[g->sp - 2] != g->stack[g->sp - 3]) break;
        op(g, 0x1B);
        g->sp -= 2;
        break;
    default:
        op(g, 0x01);
    }
}

// One function body: as many steps as the input says, then whatever it takes
// to end with the function's results on the stack.
static void body(Gen *g, u32 type, const u32 *func_types, u32 func_total) {
    array_clear(&g->code);
    g->sp = g->depth = 0;
    g->base[0] = 0;
    g->kind[0] = 0;
    g->params = k_types[type][0];
    g->results = k_types[type][1];
    g->nparams = (u32)strlen(g->params);
    u32 steps = take(g) % 48;
    for (u32 i = 0; i < steps && g->at < g->size; i++) step(g, func_types, func_total);
    while (g->depth) close_block(g);
    // Keep what was computed when it has the right type.
    bool keep = *g->results && g->sp && top(g) == *g->results;
    if (keep) {
        op(g, 0x21);
        wb_u32(&g->code, local_of(g, *g->results));
        g->sp--;
    }
    drop_to_base(g);
    if (keep) {
        op(g, 0x20);
        wb_u32(&g->code, local_of(g, *g->results));
    } else if (*g->results) {
        constant(g, *g->results);
    }
    op(g, 0x0B);
}

static ByteBuf generate(const u8 *data, usize size, u32 *func_count) {
    Gen g = {.data = data, .size = size};
    WasmBuild b = {0};
    for (u32 i = 0; i < TYPE_COUNT; i++) wb_type(&b, k_types[i][0], k_types[i][1]);
    u32 func_types[IMPORT_COUNT + 6];
    for (u32 i = 0; i < IMPORT_COUNT; i++) {
        wb_import(&b, "wye", k_imports[i].name, k_imports[i].type);
        func_types[i] = k_imports[i].type;
    }
    u32 own = 1 + take(&g) % 5;
    // The first one is the command: it takes and returns nothing.
    func_types[IMPORT_COUNT] = 0;
    for (u32 i = 1; i < own; i++) func_types[IMPORT_COUNT + i] = take(&g) % OWN_TYPES;
    wb_memory(&b, 1, 2);
    wb_table(&b, 8);
    wb_global(&b, 'i', true, (i8)take(&g));
    wb_global(&b, 'I', true, (i64)take(&g) << 40);
    u32 entries[6];
    for (u32 i = 0; i < 6; i++) entries[i] = take(&g) % (IMPORT_COUNT + own);
    wb_elem(&b, 1, entries, 6);
    u8 text[32];
    for (u32 i = 0; i < sizeof text; i++) text[i] = take(&g);
    wb_data(&b, 16, text, sizeof text);
    for (u32 i = 0; i < own; i++) {
        body(&g, func_types[IMPORT_COUNT + i], func_types, IMPORT_COUNT + own);
        u32 f = wb_func(&b, func_types[IMPORT_COUNT + i], "iIfF", g.code.items, g.code.len);
        char name[8] = {'f', (char)('0' + i), 0};
        wb_export(&b, name, 0, f);
    }
    array_free(&g.code);
    *func_count = own;
    return wb_finish(&b);
}

// --- running ----------------------------------------------------------------------

// A host that parks the run on some of its calls: `pattern` says which, a bit
// per call. The answer is kept for wasm_resume.
typedef struct Parking {
    u32 pattern, calls;
    u64 answer;
} Parking;

static WasmTrap answer(void *user, u64 value, u64 *result) {
    Parking *park = user;
    if (park && park->pattern >> (park->calls++ % 32) & 1) {
        park->answer = value;
        return WASM_SUSPENDED;
    }
    *result = value;
    return WASM_OK;
}

static WasmTrap stub(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    // Looks at the memory the way a real host function would.
    const u8 *bytes = wasm_memory(inst, (u32)args[0], 4);
    return answer(user, bytes ? bytes[0] : 7, result);
}

static WasmTrap stub_none(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    return answer(user, 0xFFFFFFFF12345678ull, result);
}

static const WasmImport k_stubs[] = {
    {"wye", "replace", "iiii:i", stub},
    {"wye", "text_read", "iii:i", stub},
    {"wye", "message", "ii:", stub},
    {"wye", "text_len", ":i", stub_none},
    {"wye", "selection_start", "i:i", stub},
    {"wye", "path", "ii:i", stub},
    {"wye", "log", "ii:", stub},
};

static WasmLimits small_limits(void) {
    return (WasmLimits){
        .max_pages = 2, .max_table = 64, .max_depth = 40, .max_values = 4096, .fuel = 20000};
}

typedef struct Outcome {
    WasmTrap trap[6];
    u64 value[6];
} Outcome;

// Calls every exported function "f0".."f5" that takes at most two arguments.
// With a `pattern`, the host parks the run on the calls it names and the run
// is resumed with the answer, on the fuel it had: the outcome must not change.
static bool run_all(const WasmModule *m, const u8 *data, usize size, u32 pattern, Outcome *out) {
    WasmLimits limits = small_limits();
    Parking park = {0};
    WasmInstance *in = wasm_instantiate(m, k_stubs, ARRAY_LEN(k_stubs), &park, &limits, NULL, 0);
    if (!in) return false;
    park.pattern = pattern; // a start function cannot be parked
    for (u32 i = 0; i < 6; i++) {
        char name[8] = {'f', (char)('0' + i), 0};
        u32 params, results;
        out->trap[i] = WASM_TRAP_CALL;
        out->value[i] = 0;
        if (!wasm_exports(m, str_from_cstr(name), &params, &results) || params > 4 || results > 1)
            continue;
        u64 args[4] = {0};
        for (u32 k = 0; k < params; k++)
            args[k] = (size ? data[(i + k) % size] : 0) * 0x0101010101010101ull;
        wasm_set_fuel(in, limits.fuel);
        out->trap[i] = wasm_call(in, str_from_cstr(name), args, params, &out->value[i], results);
        while (out->trap[i] == WASM_SUSPENDED) {
            ASSERT(wasm_suspended(in));
            ASSERT(wasm_call(in, str_from_cstr(name), args, params, &out->value[i], results) ==
                   WASM_TRAP_CALL);
            out->trap[i] = wasm_resume(in, park.answer, &out->value[i]);
        }
        ASSERT(!wasm_suspended(in));
        ASSERT(wasm_fuel(in) <= limits.fuel);
        ASSERT(wasm_memory_pages(in) <= limits.max_pages);
    }
    wasm_instance_free(in);
    return true;
}

// The editor a fuzzed command talks to. It checks what it is given.
static const char k_text[] = "h\xC3\xA9llo w\xC3\xB6rld\nline two \xF0\x9F\x98\x80\n";

static bool host_document(void *user, Arena *arena, ExtDocument *out) {
    UNUSED(user);
    UNUSED(arena);
    static const ExtRange selections[] = {{3, 7}, {14, 14}};
    out->text = S(k_text);
    out->path = S("/project/file.txt");
    out->language = S("c");
    out->selections = selections;
    out->selection_count = 2;
    return true;
}

static bool host_apply(void *user, const Replacement *edits, u32 count) {
    u32 *applied = user;
    Str text = S(k_text);
    ASSERT(count > 0);
    for (u32 i = 0; i < count; i++) {
        ASSERT(edits[i].start <= edits[i].end && edits[i].end <= text.len);
        ASSERT(i == 0 || edits[i].start > edits[i - 1].end);
        ASSERT(edits[i].start == text.len || utf8_is_boundary((u8)text.ptr[edits[i].start]));
        ASSERT(edits[i].end == text.len || utf8_is_boundary((u8)text.ptr[edits[i].end]));
        ASSERT(utf8_valid(edits[i].text));
    }
    (*applied)++;
    return true;
}

static void host_say(void *user, Str text) {
    UNUSED(user);
    ASSERT(utf8_valid(text) && text.len <= 4096);
}

static void run_as_command(WasmModule *m) {
    Extension *ext = extension_parse(S("{\"id\": \"f\", \"module\": \"m.wasm\", \"commands\": "
                                       "[{\"id\": \"f0\", \"title\": \"F\"}]}"),
                                     NULL, 0);
    ASSERT(ext);
    ext->module = m; // freed with the extension
    u32 applied = 0;
    ExtHost host = {&applied, host_document, host_apply, host_say, host_say};
    WasmLimits limits = small_limits();
    char error[200];
    bool ok = extension_run(ext, S("f0"), &host, &limits, error, sizeof error);
    ASSERT(ok ? !error[0] : error[0] != 0);
    ASSERT(applied <= 1 && (ok || !applied));
    extension_free(ext);
}

// A registry's index, and versions: entries valid and sorted; versions ordered consistently.
static void check_index(Str text) {
    Arena *a = arena_new(0);
    RegistryEntry *e;
    u32 n;
    char error[200];
    if (ext_registry_parse(text, a, &e, &n, error, sizeof error)) {
        for (u32 i = 0; i < n; i++) {
            ASSERT(extension_id_ok(e[i].id) && ext_version_valid(e[i].version));
            ASSERT(e[i].sha256.len == 64 && e[i].archive.len);
            if (i) ASSERT(!str_eq(e[i - 1].id, e[i].id));
            Str url = ext_registry_resolve(a, S("/r/index.json"), e[i].archive);
            ASSERT(!url.len || str_find(url, S("/../")) == STR_NPOS);
        }
    }
    Str *ids;
    u32 m = ext_disabled_parse(text, a, &ids);
    for (u32 i = 0; i < m; i++) ASSERT(extension_id_ok(ids[i]));
    // Versions from the text, against each other.
    usize cut1 = text.len / 3, cut2 = 2 * text.len / 3;
    Str v[3] = {str_sub(text, 0, cut1), str_sub(text, cut1, cut2), str_sub(text, cut2, text.len)};
    for (int i = 0; i < 3; i++) {
        ASSERT(ext_version_compare(v[i], v[i]) == 0);
        for (int k = 0; k < 3; k++)
            ASSERT(ext_version_compare(v[i], v[k]) == -ext_version_compare(v[k], v[i]));
    }
    arena_free(a);
}

static void check_manifest(Str text) {
    char error[200];
    Extension *ext = extension_parse(text, error, sizeof error);
    if (!ext) {
        ASSERT(error[0]);
        return;
    }
    // What was accepted is safe to make names and paths of.
    ASSERT(extension_id_ok(ext->id));
    if (ext->module_path.len) ASSERT(extension_path_ok(ext->module_path));
    for (u32 i = 0; i < ext->language_count; i++) {
        const ExtLanguage *lang = &ext->languages[i];
        ASSERT(lang->name.len && lang->name.len < 32);
        if (lang->grammar.len) ASSERT(extension_path_ok(lang->grammar) && ext->native);
        if (lang->lsp) ASSERT(ext->native);
        if (lang->queries.len) ASSERT(extension_path_ok(lang->queries));
    }
    for (u32 i = 0; i < ext->theme_count; i++) ASSERT(extension_path_ok(ext->themes[i].path));
    for (u32 i = 0; i < ext->command_count; i++)
        ASSERT(4 + ext->id.len + 1 + ext->commands[i].id.len <= 47 && ext->commands[i].title.len);
    ASSERT(ext->api >= 1 && ext->api <= EXT_API_VERSION);
    for (u32 i = 0; i < ext->setting_count; i++)
        ASSERT(ext->settings[i].key.len && ext->settings[i].fallback);
    // Events are functions of a version 2 module, and their filters are usable as they are.
    if (ext->event_count) ASSERT(ext->api >= 2 && ext->module_path.len);
    for (u32 i = 0; i < ext->event_count; i++) {
        const ExtEvent *event = &ext->events[i];
        ASSERT(event->on < EXT_EVENT_KINDS && event->function.len && event->function.len <= 64);
        ASSERT(ext_event_name(event->on)[0]);
        if (event->on == EXT_ON_PROJECT_OPEN) ASSERT(!event->language_count && !event->path_count);
        for (u32 k = 0; k < event->path_count; k++)
            ASSERT(event->paths[k].len && str_find_char(event->paths[k], ',') == STR_NPOS);
        ext_event_matches(event, S("c"), S("src/a.c"));
        ext_event_matches(event, S(""), S(""));
    }
    // What was accepted as a permission is what the checks at run time take, and nothing a
    // manifest may not list got through.
    const ExtPermissions *may = &ext->permissions;
    if (may->exec_count || may->net_count || may->action_count) ASSERT(ext->api >= 2);
    for (u32 i = 0; i < may->exec_count; i++) {
        ASSERT(ext_may_exec(ext, may->exec[i]));
        ASSERT(str_find_char(may->exec[i], '/') == STR_NPOS && may->exec[i].len);
    }
    Arena *arena = arena_new(0);
    for (u32 i = 0; i < may->net_count; i++)
        ASSERT(ext_may_reach(ext, str_fmt(arena, "https://%.*s/x", STR_ARG(may->net[i]))));
    for (u32 i = 0; i < may->action_count; i++) {
        ASSERT(!ext_action_forbidden(may->actions[i]));
        ASSERT(ext_may_act(ext, may->actions[i]));
    }
    ASSERT(!ext_may_act(ext, S("install-extension:/tmp/x")) && !ext_may_act(ext, S("ext:a.b")));
    ASSERT(!ext_asks_more(ext, ext) || ext->native);
    ext_permissions_text(arena, ext);
    arena_free(arena);
    extension_free(ext);
}

// Manifests out of pieces: random bytes are rarely even JSON.
static void manifest_from_tokens(const u8 *data, usize size, ByteBuf *out) {
    static const char *const tokens[] = {
        "{",
        "}",
        "[",
        "]",
        ",",
        ":",
        "\"id\"",
        "\"a\"",
        "\"name\"",
        "\"module\"",
        "\"m.wasm\"",
        "\"languages\"",
        "\"themes\"",
        "\"commands\"",
        "\"path\"",
        "\"title\"",
        "\"grammar\"",
        "\"queries\"",
        "\"extensions\"",
        "\"filenames\"",
        "\"lsp\"",
        "\"command\"",
        "\"keys\"",
        "\"menu\"",
        "\"function\"",
        "\"symbol\"",
        "\"../x\"",
        "\"/abs\"",
        "\"a/b\"",
        "\"q\"",
        "\"Edit\"",
        "\"ctrl-alt-u\"",
        "\"x y\"",
        "\"\"",
        "true",
        "7",
        "null",
        "\"tab_width\"",
        "\"use_tabs\"",
        "{\"id\":\"ok\",",
        "\"commands\":[{\"id\":\"c\",\"title\":\"C\"}]",
        "\"languages\":[{\"name\":\"q\",",
        "\"themes\":[{\"name\":\"t\",\"path\":\"t.json\"}]",
        // Version 2: settings and events.
        "\"api\"",
        "2",
        "\"api\":2,\"module\":\"m.wasm\",",
        "\"settings\"",
        "\"type\"",
        "\"default\"",
        "\"description\"",
        "\"string\"",
        "\"number\"",
        "\"boolean\"",
        "\"settings\":{\"k\":{\"type\":\"string\",\"default\":\"v\"}}",
        "\"events\"",
        "\"on\"",
        "\"paths\"",
        "\"will-save\"",
        "\"project-open\"",
        "\"change\"",
        "\"**/*.c\"",
        "\"a,b\"",
        "\"!x\"",
        "\"events\":[{\"on\":\"save\",\"function\":\"f\"",
        // Permissions.
        "\"permissions\"",
        "\"exec\"",
        "\"net\"",
        "\"actions\"",
        "\"tr\"",
        "\"a.org\"",
        "\"save\"",
        "\"theme:*\"",
        "\"install-extension:x\"",
        "\"trust-folder\"",
        "\"permissions\":{\"exec\":[\"tr\"],\"net\":[\"a.org\"],\"actions\":[\"save\"]}",
    };
    for (usize i = 0; i < size; i++) {
        const char *token = tokens[data[i] % ARRAY_LEN(tokens)];
        array_append(out, (const u8 *)token, strlen(token));
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Outcome first, second;
    // As it is.
    WasmModule *raw = wasm_parse(data, size, NULL, 0);
    if (raw) run_all(raw, data, size, 0, &first);
    if (raw) run_all(raw, data, size, 0x5A5A5A5Au, &first);
    wasm_module_free(raw);

    // A module that is valid by construction.
    u32 funcs;
    ByteBuf bytes = generate(data, size, &funcs);
    char error[200];
    WasmModule *m = wasm_parse(bytes.items, bytes.len, error, sizeof error);
    if (!m) {
        // The generator and the validator disagree: one of them is wrong.
        fprintf(stderr, "generated module refused: %s\n", error);
        ASSERT(m);
    }
    u32 pattern = 0;
    for (usize i = 0; i < size && i < 4; i++) pattern |= (u32)data[size - 1 - i] << (8 * i);
    Outcome parked;
    ASSERT(run_all(m, data, size, 0, &first));
    ASSERT(run_all(m, data, size, 0, &second));
    ASSERT(run_all(m, data, size, pattern | 1, &parked));
    for (u32 i = 0; i < 6; i++) {
        ASSERT(first.trap[i] == second.trap[i]);
        ASSERT(first.trap[i] != WASM_OK || first.value[i] == second.value[i]);
        ASSERT(first.trap[i] == parked.trap[i]);
        ASSERT(first.trap[i] != WASM_OK || first.value[i] == parked.value[i]);
        ASSERT((i < funcs) == (first.trap[i] != WASM_TRAP_CALL));
    }
    run_as_command(m); // takes the module

    // The same module, damaged in a few places.
    for (u32 round = 0; round < 4 && size >= 3; round++) {
        ByteBuf copy = {0};
        array_append(&copy, bytes.items, bytes.len);
        u32 hits = 1 + data[round % size] % 3;
        for (u32 h = 0; h < hits; h++) {
            usize at = 8 + (data[(round + h) % size] * 131u + data[(round * 7 + h + 1) % size]) %
                               (copy.len - 8);
            copy.items[at] ^= (u8)(1u << (data[(round + 2 * h + 2) % size] & 7));
        }
        WasmModule *damaged = wasm_parse(copy.items, copy.len, NULL, 0);
        if (damaged) run_all(damaged, data, size, round & 1 ? 0xFFFFFFFFu : 0, &second);
        wasm_module_free(damaged);
        array_free(&copy);
    }
    array_free(&bytes);

    check_manifest((Str){(const char *)data, size});
    ByteBuf text = {0};
    manifest_from_tokens(data, size, &text);
    check_manifest((Str){(const char *)text.items, text.len});
    check_index((Str){(const char *)data, size});
    check_index((Str){(const char *)text.items, text.len});
    array_free(&text);
    return 0;
}
