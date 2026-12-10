// The control socket's requests (net/control) and the thread ids and modes they carry, from
// arbitrary bytes: parsing never crashes, and what parses is a request with an id, a method and
// an object of parameters.
#include "ai/thread_file.h"
#include "ai/tools.h"
#include "net/control.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str line = {(const char *)data, size};
    ControlRequest r;
    int code = 0;
    Str why = S("");
    if (control_parse(arena, line, &r, &code, &why)) {
        ASSERT(r.id.len && r.method.len && r.params && r.params->type == JSON_OBJECT);
        Str id = json_str(json_get(r.params, "id"), S(""));
        if (thread_id_valid(id)) ASSERT(id.len < 40);
        ToolMode mode;
        if (tool_mode_parse(json_str(json_get(r.params, "mode"), S("")), &mode))
            ASSERT(mode < TOOL_MODE_COUNT);
    } else {
        ASSERT(code != 0 && why.len);
    }
    arena_free(arena);
    return 0;
}
