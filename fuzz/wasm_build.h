// Assembles WebAssembly modules byte by byte, for the tests and the fuzz
// target of ext/wasm: no WebAssembly toolchain is needed to run them.
//
//   WasmBuild b = {0};
//   u32 t = wb_type(&b, "ii", "i");            // i I f F: i32 i64 f32 f64
//   u32 f = wb_func(&b, t, "", code, sizeof code);
//   wb_export(&b, "add", 0, f);
//   ByteBuf bytes = wb_finish(&b);              // frees the builder
#ifndef WYE_WASM_BUILD_H
#define WYE_WASM_BUILD_H

#include "base/array.h"
#include "base/base.h"

typedef struct WasmBuild {
    ByteBuf types, imports, funcs, tables, mems, globals, exports, elems, code, data;
    u32 type_count, import_count, func_count, table_count, mem_count, global_count, export_count,
        elem_count, data_count;
    bool has_start, data_count_section;
    u32 start;
} WasmBuild;

static inline void wb_byte(ByteBuf *out, u8 b) {
    array_push(out, b);
}

static inline void wb_u32(ByteBuf *out, u32 v) {
    do {
        u8 b = v & 0x7F;
        v >>= 7;
        wb_byte(out, (u8)(b | (v ? 0x80 : 0)));
    } while (v);
}

static inline void wb_s64(ByteBuf *out, i64 v) {
    for (;;) {
        u8 b = (u8)(v & 0x7F);
        v >>= 7; // arithmetic
        bool done = (v == 0 && !(b & 0x40)) || (v == -1 && (b & 0x40));
        wb_byte(out, (u8)(b | (done ? 0 : 0x80)));
        if (done) break;
    }
}

static inline void wb_bytes(ByteBuf *out, const void *p, usize n) {
    array_append(out, (const u8 *)p, n);
}

static inline void wb_name(ByteBuf *out, const char *name) {
    wb_u32(out, (u32)strlen(name));
    wb_bytes(out, name, strlen(name));
}

static inline u8 wb_valtype(char c) {
    return c == 'i' ? 0x7F : c == 'I' ? 0x7E : c == 'f' ? 0x7D : 0x7C;
}

static inline void wb_types(ByteBuf *out, const char *letters) {
    wb_u32(out, (u32)strlen(letters));
    for (const char *p = letters; *p; p++) wb_byte(out, wb_valtype(*p));
}

static inline u32 wb_type(WasmBuild *b, const char *params, const char *results) {
    wb_byte(&b->types, 0x60);
    wb_types(&b->types, params);
    wb_types(&b->types, results);
    return b->type_count++;
}

// Imports come before every wb_func: they take the first function indices.
static inline u32 wb_import(WasmBuild *b, const char *module, const char *name, u32 type) {
    wb_name(&b->imports, module);
    wb_name(&b->imports, name);
    wb_byte(&b->imports, 0);
    wb_u32(&b->imports, type);
    return b->import_count++;
}

// `locals` lists the types of the local variables; `code` ends with 0x0B.
static inline u32 wb_func(WasmBuild *b, u32 type, const char *locals, const u8 *code, usize len) {
    wb_u32(&b->funcs, type);
    ByteBuf body = {0};
    wb_u32(&body, (u32)strlen(locals));
    for (const char *p = locals; *p; p++) {
        wb_u32(&body, 1);
        wb_byte(&body, wb_valtype(*p));
    }
    wb_bytes(&body, code, len);
    wb_u32(&b->code, (u32)body.len);
    wb_bytes(&b->code, body.items, body.len);
    array_free(&body);
    return b->import_count + b->func_count++;
}

// kind: 0 function, 1 table, 2 memory, 3 global.
static inline void wb_export(WasmBuild *b, const char *name, u8 kind, u32 index) {
    wb_name(&b->exports, name);
    wb_byte(&b->exports, kind);
    wb_u32(&b->exports, index);
    b->export_count++;
}

// max == 0: no maximum.
static inline void wb_memory(WasmBuild *b, u32 min, u32 max) {
    wb_byte(&b->mems, max ? 1 : 0);
    wb_u32(&b->mems, min);
    if (max) wb_u32(&b->mems, max);
    b->mem_count++;
}

static inline void wb_table(WasmBuild *b, u32 min) {
    wb_byte(&b->tables, 0x70);
    wb_byte(&b->tables, 0);
    wb_u32(&b->tables, min);
    b->table_count++;
}

// An integer global; `type` is 'i' or 'I'.
static inline u32 wb_global(WasmBuild *b, char type, bool mutable, i64 init) {
    wb_byte(&b->globals, wb_valtype(type));
    wb_byte(&b->globals, mutable);
    wb_byte(&b->globals, type == 'i' ? 0x41 : 0x42);
    wb_s64(&b->globals, init);
    wb_byte(&b->globals, 0x0B);
    return b->global_count++;
}

static inline void wb_elem(WasmBuild *b, u32 offset, const u32 *funcs, u32 count) {
    wb_u32(&b->elems, 0);
    wb_byte(&b->elems, 0x41);
    wb_s64(&b->elems, (i32)offset);
    wb_byte(&b->elems, 0x0B);
    wb_u32(&b->elems, count);
    for (u32 i = 0; i < count; i++) wb_u32(&b->elems, funcs[i]);
    b->elem_count++;
}

static inline u32 wb_data(WasmBuild *b, u32 offset, const void *bytes, u32 len) {
    wb_u32(&b->data, 0);
    wb_byte(&b->data, 0x41);
    wb_s64(&b->data, (i32)offset);
    wb_byte(&b->data, 0x0B);
    wb_u32(&b->data, len);
    wb_bytes(&b->data, bytes, len);
    return b->data_count++;
}

// A segment for memory.init; the module then has a data count section.
static inline u32 wb_passive_data(WasmBuild *b, const void *bytes, u32 len) {
    wb_u32(&b->data, 1);
    wb_u32(&b->data, len);
    wb_bytes(&b->data, bytes, len);
    b->data_count_section = true;
    return b->data_count++;
}

static inline void wb_section(ByteBuf *out, u8 id, u32 count, ByteBuf *body) {
    if (count) {
        ByteBuf head = {0};
        wb_u32(&head, count);
        wb_byte(out, id);
        wb_u32(out, (u32)(head.len + body->len));
        wb_bytes(out, head.items, head.len);
        wb_bytes(out, body->items, body->len);
        array_free(&head);
    }
    array_free(body);
}

static inline ByteBuf wb_finish(WasmBuild *b) {
    ByteBuf out = {0};
    wb_bytes(&out, "\0asm\1\0\0\0", 8);
    wb_section(&out, 1, b->type_count, &b->types);
    wb_section(&out, 2, b->import_count, &b->imports);
    wb_section(&out, 3, b->func_count, &b->funcs);
    wb_section(&out, 4, b->table_count, &b->tables);
    wb_section(&out, 5, b->mem_count, &b->mems);
    wb_section(&out, 6, b->global_count, &b->globals);
    wb_section(&out, 7, b->export_count, &b->exports);
    if (b->has_start) {
        ByteBuf index = {0};
        wb_u32(&index, b->start);
        wb_byte(&out, 8);
        wb_u32(&out, (u32)index.len);
        wb_bytes(&out, index.items, index.len);
        array_free(&index);
    }
    wb_section(&out, 9, b->elem_count, &b->elems);
    if (b->data_count_section) {
        ByteBuf count = {0};
        wb_u32(&count, b->data_count);
        wb_byte(&out, 12);
        wb_u32(&out, (u32)count.len);
        wb_bytes(&out, count.items, count.len);
        array_free(&count);
    }
    wb_section(&out, 10, b->func_count, &b->code);
    wb_section(&out, 11, b->data_count, &b->data);
    *b = (WasmBuild){0};
    return out;
}

#endif
