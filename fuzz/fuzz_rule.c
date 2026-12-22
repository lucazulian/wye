// The person's rules and agent profiles, on arbitrary bytes:
//  - a rule file parses whatever it holds; its text is a suffix of the contents' first part, at
//    most RULE_MAX bytes;
//  - setting `default:` gives it back as set, with the same text and title;
//  - the input read as the "ai" object of the settings gives profiles within their limits;
//  - the input read as an agent's command names a folder that is absolute and clean, or none.
#include "ai/command_rules.h"
#include "ai/profile.h"
#include "ai/rule_library.h"
#include "base/json.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    Rule r = rule_parse(S("fuzz"), in);
    ASSERT(r.text.len <= RULE_MAX && r.text.len <= in.len);
    ASSERT(r.text.ptr >= in.ptr && r.text.ptr + r.text.len <= in.ptr + in.len);
    for (int on = 0; on < 2; on++) {
        Str set = rule_set_default(a, in, on);
        Rule again = rule_parse(S("fuzz"), set);
        ASSERT(again.is_default == (bool)on);
        ASSERT(str_eq(again.text, r.text) && again.cut == r.cut);
        ASSERT(str_eq(again.title, r.title));
        // Set again: no second header, nothing else changed.
        ASSERT(str_eq(rule_set_default(a, set, on), set));
    }
    Str prompt = rule_library_prompt(a, &r, 1);
    ASSERT(prompt.len <= RULE_DEFAULT_MAX && (prompt.len > 0) == r.is_default);
    (void)rule_block(a, &r);
    (void)rule_name_valid(in);

    Str folder;
    if (cmdrules_folder(a, S("/p/wye"), in, &folder)) {
        ASSERT(folder.len && folder.ptr[0] == '/' && !memchr(folder.ptr, 0, folder.len));
        ASSERT(str_find(folder, S("//")) == STR_NPOS && str_find(folder, S("/./")) == STR_NPOS &&
               str_find(folder, S("/../")) == STR_NPOS);
        ASSERT(folder.len == 1 || folder.ptr[folder.len - 1] != '/');
    } else {
        ASSERT(!folder.len);
    }

    JsonValue *v = json_parse(a, in, NULL);
    AiProfiles p;
    ai_profiles_load(&p, v);
    ASSERT(p.count >= 3 && p.count <= AI_PROFILES_MAX && p.chosen < p.count);
    for (u32 i = 0; i < p.count; i++) {
        ASSERT(strlen(p.items[i].id) > 0 && strlen(p.items[i].id) < sizeof p.items[i].id);
        ASSERT(ai_profile_find(&p, str_from_cstr(p.items[i].id)) == (int)i);
    }
    arena_free(a);
    return 0;
}
