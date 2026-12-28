#include "ai/profile.h"

#include "ai/tools.h"
#include "base/utf8.h"

#include <string.h>

// The bit of a built-in tool, or -1.
static int tool_index(Str name) {
    u32 count;
    const AiTool *tools = tools_builtin(&count);
    for (u32 i = 0; i < count; i++)
        if (str_eq(tools[i].name, name)) return (int)i;
    return -1;
}

static u64 all_tools(void) {
    u32 count;
    tools_builtin(&count);
    ASSERT(count <= 64);
    return count == 64 ? ~0ull : (1ull << count) - 1; // mutate: ignore (never 64 tools)
}

// Copies s into a buffer of `size` bytes, cut at a character.
static void set_text(char *dst, usize size, Str s) {
    usize n = utf8_valid_prefix(str_sub(s, 0, MIN(s.len, size - 1)));
    memcpy(dst, s.ptr, n);
    dst[n] = 0; // mutate: ignore (every buffer written here starts zeroed)
}

static AiProfile builtin(const char *id, const char *name, u64 tools_off, bool mcp_off) {
    AiProfile p = {.tools_off = tools_off, .mcp_off = mcp_off};
    set_text(p.id, sizeof p.id, str_from_cstr(id));
    set_text(p.name, sizeof p.name, str_from_cstr(name));
    return p;
}

void ai_profiles_default(AiProfiles *p) {
    *p = (AiProfiles){0}; // mutate: ignore (what a 1 would set is written over)
    static const char *const changes[] = {"edit_file",     "write_file",  "delete_file",
                                          "rename_file",   "run_command", "delegate",
                                          "generate_image"};
    u64 ask_off = 0;
    for (usize i = 0; i < ARRAY_LEN(changes); i++) {
        int bit = tool_index(str_from_cstr(changes[i]));
        ASSERT(bit >= 0);
        ask_off |= 1ull << bit;
    }
    // Nor does Ask act on a page: of the browser it has what reads one.
    u32 count;
    const AiTool *tools = tools_builtin(&count);
    for (u32 i = 0; i < count; i++)
        if (tool_acts_on_a_page(tools[i].name)) ask_off |= 1ull << i;
    p->items[p->count++] = builtin("write", "Write", 0, false);
    p->items[p->count++] = builtin("ask", "Ask", ask_off, true);
    p->items[p->count++] = builtin("minimal", "Minimal", all_tools(), true);
}

void ai_profiles_load(AiProfiles *p, const JsonValue *ai) {
    usize id_cap = sizeof p->items[0].id; // mutate: ignore (every item's is the same size)
    ai_profiles_default(p);
    const JsonValue *profiles = json_get(ai, "profiles");
    u32 count = profiles && profiles->type == JSON_OBJECT ? profiles->member_count : 0;
    for (u32 i = 0; i < count; i++) { // mutate: ignore (one past is arena memory ASan cannot see)
        Str id = profiles->members[i].key;
        const JsonValue *v = profiles->members[i].value;
        if (!id.len || id.len >= id_cap || memchr(id.ptr, 0, id.len) || v->type != JSON_OBJECT)
            continue;
        AiProfile q = {.tools_off = all_tools()};
        set_text(q.id, sizeof q.id, id);
        set_text(q.name, sizeof q.name, json_str(json_get(v, "name"), id));
        if (!q.name[0]) set_text(q.name, sizeof q.name, id);
        const JsonValue *tools = json_get(v, "tools");
        u32 tool_count = tools && tools->type == JSON_OBJECT ? tools->member_count : 0;
        for (u32 t = 0; t < tool_count; t++) { // mutate: ignore (as above)
            int bit = tool_index(tools->members[t].key);
            if (bit < 0) continue;
            if (json_bool(tools->members[t].value, false))
                q.tools_off &= ~(1ull << bit);
            else
                q.tools_off |= 1ull << bit;
        }
        q.mcp_off = !json_bool(json_get(v, "enable_all_context_servers"), false);
        int at = ai_profile_find(p, id);
        if (at >= 0)
            p->items[at] = q;
        else if (p->count < AI_PROFILES_MAX)
            p->items[p->count++] = q;
    }
    int chosen = ai_profile_find(p, json_str(json_get(ai, "default_profile"), S("")));
    if (chosen >= 0) p->chosen = (u32)chosen; // mutate: ignore (0 is chosen already)
}

int ai_profile_find(const AiProfiles *p, Str id) {
    for (u32 i = 0; i < p->count; i++)
        if (str_eq(str_from_cstr(p->items[i].id), id)) return (int)i;
    return -1;
}

bool ai_profile_offers(const AiProfile *p, Str tool) {
    int bit = tool_index(tool);
    if (bit >= 0) return !(p->tools_off >> bit & 1);
    return str_find(tool, S("__")) != STR_NPOS && !p->mcp_off;
}
