// ai/profile: agent profiles, the sets of tools Wye's own agent is offered, as Zed has them:
// "write" (every tool), "ask" (reading and searching only) and "minimal" (no tool), and those
// the settings add or change. Headless.
//
// "ai": { "default_profile": "write",
//         "profiles": { "review": { "name": "Review",
//                                   "tools": { "read_file": true, "search": true },
//                                   "enable_all_context_servers": false } } }
// A profile of the settings offers the tools it sets to true, and the MCP servers' tools when
// "enable_all_context_servers" is true. One with the id of a built-in profile replaces it.
#ifndef WYE_AI_PROFILE_H
#define WYE_AI_PROFILE_H

#include "base/json.h"
#include "base/str.h"

#define AI_PROFILES_MAX 16

typedef struct AiProfile {
    char id[32];
    char name[64];
    u64 tools_off; // bit i: the i-th of tools_builtin() is not offered
    bool mcp_off;  // the MCP servers' tools are not offered
} AiProfile;

typedef struct AiProfiles {
    AiProfile items[AI_PROFILES_MAX];
    u32 count;
    u32 chosen; // the default profile's index
} AiProfiles;

// The three built-in profiles, "write" chosen.
void ai_profiles_default(AiProfiles *p);
// The built-in ones, then the "profiles" and "default_profile" of the "ai" object (may be NULL).
// Unknown tool names are ignored; ids are at most 31 bytes, names 63; past AI_PROFILES_MAX
// profiles the rest are ignored.
void ai_profiles_load(AiProfiles *p, const JsonValue *ai);
// The index of a profile by id, or -1.
int ai_profile_find(const AiProfiles *p, Str id);
// Whether a profile offers a tool, by its name ("read_file"; "server__tool" for an MCP one).
bool ai_profile_offers(const AiProfile *p, Str tool);

#endif
