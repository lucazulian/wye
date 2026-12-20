// User snippet files on arbitrary bytes: the first part of the input is a snippets file, the
// rest the line before the cursor.
//  - a file is accepted or refused without crashing, and what is kept has a prefix and a body;
//  - every match takes no more than the text before the cursor and the prefix, at least the
//    word typed, and is the start of its prefix;
//  - every body expands through the snippet engine with its stops inside the text.
#include "base/arena.h"
#include "language/snippet.h"
#include "workspace/user_snippets.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    usize cut = str_find_char(in, '\x01');
    if (cut == STR_NPOS) cut = in.len;
    Str file = str_sub(in, 0, cut), before = str_sub(in, MIN(cut + 1, in.len), in.len);
    UserSnippets set = {0};
    Str error = {0};
    bool ok = user_snippets_parse(&set, file, size % 2 ? S("c") : S(""), &error);
    ASSERT(ok || error.len);
    ASSERT(ok || !set.items.len);
    for (usize i = 0; i < set.items.len; i++) {
        const UserSnippet *s = &set.items.items[i];
        ASSERT(s->prefix_count >= 1 && s->prefix_count <= USER_SNIPPETS_MAX_PREFIXES);
        for (u32 k = 0; k < s->prefix_count; k++) ASSERT(s->prefixes[k].len);
        if (i < 32) {
            Snippet sn = snippet_parse(a, s->body, S("  "), S("    "), NULL);
            ASSERT(sn.count >= 1);
            for (u32 k = 0; k < sn.count; k++)
                ASSERT(sn.stops[k].start <= sn.stops[k].end && sn.stops[k].end <= sn.text.len);
        }
    }
    u32 word = (u32)(size % 7);
    UserSnippetMatch m[64];
    u32 n = user_snippets_match(&set, S("c"), before, word, m, 64);
    ASSERT(n <= 64);
    for (u32 i = 0; i < n; i++) {
        ASSERT(m[i].replace <= before.len && m[i].replace <= m[i].prefix.len);
        ASSERT(m[i].replace == 0 || m[i].replace >= MIN(word, (u32)before.len));
        ASSERT(user_snippet_applies(m[i].snippet, S("c")));
    }
    user_snippets_free(&set);
    arena_free(a);
    return 0;
}
