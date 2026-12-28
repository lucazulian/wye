// A page's accessibility tree and its document, on arbitrary bytes read as JSON, and on a tree
// made of the bytes:
//  - the snapshot is valid UTF-8 within its bound, with no control byte but the line break;
//  - every reference written in it is one the references know, and no more are known than
//    were written;
//  - the value of a protected field is not in it;
//  - a name quoted is one line between quotes, whose inner quotes are all escaped.
#include "base/json.h"
#include "base/utf8.h"
#include "browser/snapshot.h"

#include <stdio.h>
#include <string.h>

#define SECRET "s3cr3tvalue"

static void check_text(Str text, const SnapshotRefs *refs, usize max) {
    ASSERT(text.len <= max && utf8_valid(text));
    u32 written = 0;
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        ASSERT(c == '\n' || (c >= 0x20 && c != 0x7f));
    }
    // A reference is the last thing in brackets a line's element has; a name cannot hold an
    // unescaped quote, so "] or [eN] outside quotes is the snapshot's own.
    bool quoted = false;
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == '\n')
            quoted = false;
        else if (c == '\\' && quoted)
            i++;
        else if (c == '"')
            quoted = !quoted;
        else if (c == '[' && !quoted && i + 1 < text.len && text.ptr[i + 1] == 'e') {
            usize end = i;
            while (end < text.len && text.ptr[end] != ']' && text.ptr[end] != '\n') end++;
            u32 node;
            ASSERT(end < text.len && text.ptr[end] == ']');
            ASSERT(snapshot_ref_node(refs, str_sub(text, i, end + 1), &node));
            written++;
        }
    }
    ASSERT(refs->nodes.len <= written);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    SnapshotRefs refs = {0};
    Str text;
    const char *error = NULL;

    Str quoted = snapshot_quote(a, in);
    ASSERT(quoted.len >= 2 && quoted.ptr[0] == '"' && quoted.ptr[quoted.len - 1] == '"');
    ASSERT(utf8_valid(quoted));
    for (usize i = 1; i + 1 < quoted.len; i++) {
        ASSERT((u8)quoted.ptr[i] >= 0x20 && quoted.ptr[i] != 0x7f);
        if (quoted.ptr[i] == '\\')
            i++, ASSERT(i + 1 < quoted.len);
        else
            ASSERT(quoted.ptr[i] != '"');
    }

    // The bytes as the browser's own answers.
    const JsonValue *v = json_parse(a, str_dup(a, in), NULL);
    u32 *protected = NULL;
    u32 protected_count = snapshot_protected(a, v, &protected);
    SnapshotOptions o = {.title = in,
                         .url = in,
                         .protected = protected,
                         .protected_count = protected_count,
                         .max = size > 2 ? 200 + data[2] * 16u : 0};
    usize max = o.max ? o.max : SNAPSHOT_MAX;
    if (snapshot_text(a, v, &o, &refs, &text, &error))
        check_text(text, &refs, max);
    else
        ASSERT(error);

    // A tree made of the bytes: each node takes three of them.
    ByteBuf tree = {0};
    u32 secret_node = 0;
    u32 count = (u32)MIN(size / 3, 60);
    array_push(&tree, '[');
    for (u32 i = 0; i < count; i++) {
        static const char *const k_roles[] = {"RootWebArea", "button",     "textbox", "generic",
                                              "StaticText",  "link",       "none",    "heading",
                                              "checkbox",    "combo\\nbox"};
        const u8 *b = data + 3 * i;
        char node[512];
        bool field = b[0] % 10 == 2;
        if (field && !secret_node && (b[1] & 1)) secret_node = 100 + i;
        int n =
            snprintf(node, sizeof node,
                     "%s{\"nodeId\":\"%u\",\"backendDOMNodeId\":%u,\"role\":{\"value\":\"%s\"},"
                     "\"name\":{\"value\":\"n\\\"%u\\n[e%u]\"},%s\"value\":{\"value\":\"%s\"},"
                     "\"childIds\":[\"%u\",\"%u\"]}",
                     i ? "," : "", i, 100 + i, k_roles[b[0] % 10], b[1], b[2],
                     b[1] & 2 ? "\"ignored\":true," : "", secret_node == 100 + i ? SECRET : "plain",
                     b[1] % (count + 1), b[2] % (count + 1));
        array_append(&tree, (const u8 *)node, (usize)n);
    }
    array_push(&tree, ']');
    const JsonValue *made =
        json_parse(a, str_dup(a, (Str){(const char *)tree.items, tree.len}), NULL);
    ASSERT(made);
    snapshot_refs_reset(&refs);
    SnapshotOptions p = {.title = S("t"),
                         .url = S("http://a.test/"),
                         .protected = &secret_node,
                         .protected_count = secret_node ? 1 : 0};
    if (snapshot_text(a, made, &p, &refs, &text, &error)) {
        check_text(text, &refs, SNAPSHOT_MAX);
        ASSERT(str_find(text, S(SECRET)) == STR_NPOS);
        // Taken again, the same text: every element kept its reference.
        Str again;
        ASSERT(snapshot_text(a, made, &p, &refs, &again, &error) && str_eq(again, text));
    }
    array_free(&tree);
    snapshot_refs_free(&refs);
    arena_free(a);
    return 0;
}
