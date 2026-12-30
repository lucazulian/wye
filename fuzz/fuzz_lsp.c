// Everything a language server can send, and the patch that keeps it in step.
//  - framing and snippets never crash on arbitrary bytes;
//  - any JSON goes through every reply parser without crashing, and edits that
//    are accepted are sorted and inside the text, as are highlights, lenses, links and
//    selection ranges; any string is a glob pattern that ends quickly;
//  - a patch built from random edits turns the old text into the new one.
#include "base/arena.h"
#include "base/json.h"
#include "base/utf8.h"
#include "language/lsp.h"
#include "language/rpc.h"
#include "language/snippet.h"
#include "text/patch.h"

// A disk where a path exists when its length is odd, and is a folder when it ends in '/x'.
static LspPathState fuzz_disk(void *user, Str path) {
    UNUSED(user);
    return (LspPathState){path.len % 2 == 1, str_ends_with(path, S("/x"))};
}

static void check_framing(Str s) {
    ByteBuf in = {0};
    array_append(&in, (const u8 *)s.ptr, s.len);
    usize pos = 0;
    Str body;
    for (usize last = 0; rpc_next(&in, &pos, &body) > 0; last = pos) ASSERT(pos > last);
    ASSERT(pos <= in.len);
    array_clear(&in);
    rpc_frame(&in, s);
    pos = 0;
    ASSERT(rpc_next(&in, &pos, &body) == 1 && str_eq(body, s) && pos == in.len);
    array_free(&in);
}

static void check_snippet(Arena *a, Str s) {
    Snippet sn = snippet_parse(a, s, S("  "), S("    "), NULL);
    ASSERT(sn.count >= 1 && sn.stops[sn.count - 1].number == 0);
    for (u32 i = 0; i < sn.count; i++)
        ASSERT(sn.stops[i].start <= sn.stops[i].end && sn.stops[i].end <= sn.text.len);
    if (utf8_valid(s)) ASSERT(utf8_valid(sn.text));
}

static void check_parsers(Arena *a, Str s) {
    const JsonValue *v = json_parse(a, s, NULL);
    if (!v) return;
    LspReply reply = {.result = v, .at.text = rope_from_str(S("int main() {\n  日本🙂 x;\n}\n"))};
    u32 len = rope_len(&reply.at.text), n;
    LspLocation *locations;
    lsp_parse_locations(NULL, v, a, &locations);
    LspSymbol *symbols;
    lsp_parse_symbols(NULL, v, a, &symbols);
    LspCompletionItem *items;
    bool incomplete;
    n = lsp_parse_completion(&reply, a, &items, &incomplete);
    for (u32 i = 0; i < n; i++) ASSERT(items[i].end <= len);
    LspHint *hints;
    n = lsp_parse_hints(&reply, a, &hints);
    for (u32 i = 0; i < n; i++) ASSERT(hints[i].offset <= len);
    LspToken *tokens;
    lsp_parse_tokens(&reply, a, &tokens);
    LspSignature sig;
    if (lsp_parse_signature(v, a, &sig))
        ASSERT(sig.param_start <= sig.param_end && sig.param_end <= sig.label.len);
    lsp_parse_markup(v, a);
    LspRange *ranges;
    n = lsp_parse_highlights(&reply, a, &ranges);
    for (u32 i = 0; i < n; i++) ASSERT(ranges[i].start < ranges[i].end && ranges[i].end <= len);
    n = lsp_parse_selection_ranges(&reply, a, &ranges);
    for (u32 i = 0; i < n; i++) {
        ASSERT(ranges[i].start <= ranges[i].end && ranges[i].end <= len);
        if (i) ASSERT(ranges[i].start <= ranges[i - 1].start && ranges[i].end >= ranges[i - 1].end);
    }
    LspLens *lenses;
    n = lsp_parse_lenses(&reply, a, &lenses);
    for (u32 i = 0; i < n; i++)
        ASSERT(lenses[i].offset <= len && (!i || lenses[i - 1].offset <= lenses[i].offset));
    LspLink *links;
    n = lsp_parse_links(&reply, a, &links);
    for (u32 i = 0; i < n; i++) ASSERT(links[i].start < links[i].end && links[i].end <= len);
    LspColor *colors;
    n = lsp_parse_colors(&reply, a, &colors);
    for (u32 i = 0; i < n; i++) {
        ASSERT(colors[i].start < colors[i].end && colors[i].end <= len);
        ASSERT(!i || colors[i - 1].end <= colors[i].start);
        ASSERT(colors[i].red >= 0 && colors[i].red <= 1 && colors[i].alpha >= 0 &&
               colors[i].alpha <= 1);
    }
    n = lsp_parse_linked_ranges(&reply, a, &ranges);
    ASSERT(n != 1);
    for (u32 i = 0; i < n; i++) {
        ASSERT(ranges[i].start <= ranges[i].end && ranges[i].end <= len);
        ASSERT(!i || ranges[i - 1].end <= ranges[i].start);
    }
    LspInlineCompletion *inline_items;
    n = lsp_parse_inline_completions(&reply, a, &inline_items);
    for (u32 i = 0; i < n; i++) {
        ASSERT(inline_items[i].text.len);
        if (inline_items[i].has_range)
            ASSERT(inline_items[i].start <= inline_items[i].end && inline_items[i].end <= len);
    }
    LspFold *folds;
    n = lsp_parse_folds(v, a, &folds);
    for (u32 i = 0; i < n; i++) ASSERT(folds[i].start_row < folds[i].end_row);
    LspPrepared prep;
    if (lsp_parse_prepare_rename(&reply, a, &prep) && !prep.default_behavior)
        ASSERT(prep.start <= prep.end && prep.end <= len);
    LspHierarchyItem *hier;
    static const char *const keys[] = {NULL, "from", "to"};
    for (int k = 0; k < 3; k++) {
        n = lsp_parse_hierarchy(NULL, v, keys[k], a, &hier);
        for (u32 i = 0; i < n; i++) ASSERT(hier[i].name.len && hier[i].path.len);
    }
    // Any string as a glob, against a few paths: never slow, never out of bounds.
    if (v->type == JSON_STRING) {
        lsp_glob_match(v->string, S("/tmp/a/b.c"));
        lsp_glob_match(v->string, S("src/x.rs"));
    }
    for (int utf8 = 0; utf8 < 2; utf8++) {
        LspWorkspaceEdit we;
        if (lsp_parse_workspace_edit(v, utf8, a, &we)) {
            // Every step is counted once, and a plan says something about each.
            ASSERT(we.step_count == we.count + we.op_count);
            LspEditPlan plan;
            Str error = {0};
            if (!lsp_plan_workspace_edit(&we, fuzz_disk, NULL, a, &plan, &error)) ASSERT(error.len);
        }
        LspTextEdit *edits;
        u32 count;
        Replacement *r;
        if (!lsp_parse_text_edits(v, utf8, a, &edits, &count) ||
            !lsp_resolve_edits(&reply.at.text, edits, count, a, &r))
            continue;
        for (u32 i = 0; i < count; i++) {
            ASSERT(r[i].start <= r[i].end && r[i].end <= len);
            ASSERT(i == 0 || r[i - 1].end <= r[i].start);
        }
    }
    rope_free(&reply.at.text);
}

static void check_patch(const u8 *data, usize size) {
    Rope old = rope_from_str(S("the quick brown fox jumps over the lazy dog, twice"));
    Rope now = rope_clone(&old);
    Patch patch = {0};
    for (usize i = 0; i + 3 <= size && i < 300; i += 3) {
        u32 len = rope_len(&now), start = data[i] % (len + 1);
        u32 end = MIN(len, start + data[i + 1] % 6);
        Str text = str_sub(S("ABCDEFG"), 0, data[i + 2] % 5);
        rope_replace(&now, start, end, text);
        patch_add(&patch, start, end - start, (u32)text.len);
    }
    // Applied backwards, the way changes are sent to a server.
    Rope rebuilt = rope_clone(&old);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(&now, scratch.arena);
    for (usize i = patch.len; i-- > 0;) {
        Hunk h = patch.items[i];
        ASSERT(h.old_start <= h.old_end && h.new_start <= h.new_end);
        if (i) ASSERT(patch.items[i - 1].new_end < h.new_start);
        rope_replace(&rebuilt, h.old_start, h.old_end, str_sub(text, h.new_start, h.new_end));
    }
    ASSERT(rope_eq(&rebuilt, &now));
    scratch_end(scratch);
    array_free(&patch);
    rope_free(&rebuilt);
    rope_free(&now);
    rope_free(&old);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    // A copy, so reads past the end are caught.
    Str s = str_dup(a, (Str){(const char *)data, size});
    check_framing(s);
    check_snippet(a, s);
    check_parsers(a, s);
    check_patch(data, size);
    // Random bytes rarely make JSON: also assemble replies from a grammar.
    static const char *parts[] = {
        "{",
        "}",
        "[",
        "]",
        ",",
        "\"range\":",
        "\"start\":",
        "\"end\":",
        "{\"line\":1,\"character\":3}",
        "{\"line\":0,\"character\":9}",
        "\"newText\":\"x\\ny\"",
        "\"changes\":",
        "\"items\":",
        "\"label\":\"ab\"",
        "\"textEdit\":",
        "\"data\":",
        "1,0,4,0,0",
        "\"signatures\":",
        "\"parameters\":",
        "\"label\":[0,2]",
        "\"uri\":\"file:///a%20b\"",
        "\"position\":",
        "\"children\":",
        "\"name\":\"f\"",
        "\"selectionRange\":",
        "\"edits\":",
        "\"value\":\"v\"",
        "\"documentChanges\":",
        "\"textDocument\":",
        "{\"range\":{\"start\":{\"line\":0,\"character\":1},\"end\":{\"line\":1}},\"label\":\"h\"}",
        "{\"line\":1,\"character\":1}",
        "\"parent\":",
        "\"kind\":2",
        "\"command\":{\"title\":\"t\",\"command\":\"c\"}",
        "\"target\":\"file:///x\"",
        "\"startLine\":1,\"endLine\":3",
        "\"placeholder\":\"p\"",
        "\"defaultBehavior\":true",
        "\"from\":",
        "\"to\":",
        "\"**/*.{c,h}\"",
        "\"[!a-z]?*\""};
    ByteBuf b = {0};
    for (usize i = 0; i < size && i < 64; i++) {
        const char *p = parts[data[i] % ARRAY_LEN(parts)];
        array_append(&b, (const u8 *)p, strlen(p));
    }
    check_parsers(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    arena_free(a);
    return 0;
}
