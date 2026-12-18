// Macro files on arbitrary bytes, as a file of the configuration folder may hold. Reading
// never crashes; a file that is refused leaves an empty macro and says why; one that is read
// stays within a macro's limits, holds only steps that can be run, and reads back the same
// from what is written of it.
#include "base/arena.h"
#include "workspace/macro.h"

#include <string.h>

static void check_limits(const Macro *m) {
    ASSERT(m->steps.len <= MACRO_MAX_STEPS && m->bytes <= MACRO_MAX_BYTES);
    u32 bytes = 0;
    for (usize i = 0; i < m->steps.len; i++) {
        const MacroStep *step = &m->steps.items[i];
        ASSERT(step->len > 0 && step->text[step->len] == 0);
        ASSERT(step->kind == MACRO_ACTION || step->kind == MACRO_TEXT);
        // Texts in a row are one step, and an action is a C string.
        ASSERT(i == 0 || step->kind == MACRO_ACTION || step[-1].kind == MACRO_ACTION);
        ASSERT(step->kind == MACRO_TEXT || strlen(step->text) == step->len);
        bytes += step->len;
    }
    ASSERT(bytes == m->bytes);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Macro m = {0}, again = {0};
    Str error = {0};
    if (!macro_parse(&m, (Str){(const char *)data, size}, a, &error)) {
        ASSERT(error.len > 0 && m.steps.len == 0 && m.bytes == 0);
    } else {
        ASSERT(error.len == 0);
        check_limits(&m);
        ByteBuf out = {0};
        macro_write(&m, &out);
        ASSERT(macro_parse(&again, (Str){(const char *)out.items, out.len}, a, &error));
        ASSERT(again.steps.len == m.steps.len && again.bytes == m.bytes);
        for (usize i = 0; i < m.steps.len; i++) {
            ASSERT(again.steps.items[i].kind == m.steps.items[i].kind);
            ASSERT(again.steps.items[i].len == m.steps.items[i].len);
            ASSERT(!memcmp(again.steps.items[i].text, m.steps.items[i].text, m.steps.items[i].len));
        }
        array_free(&out);
    }
    // Any bytes as a name: only a valid one could name a file.
    Str name = {(const char *)data, MIN(size, (usize)64)};
    if (macro_name_valid(name))
        ASSERT(name.len <= MACRO_MAX_NAME && !memchr(name.ptr, '/', name.len));
    macro_clear(&m);
    macro_clear(&again);
    arena_free(a);
    return 0;
}
