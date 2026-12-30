// A small language server for the tests. It keeps each document by applying
// the changes it is sent, so the tests can ask for its copy and compare.
//
//   fake_lsp [--utf16] [--full]
//
// Every "BAD" is an error; hover returns the word; completion offers a few
// items; rename replaces a word in every open document; formatting strips
// trailing spaces, and the answer for a document that holds "HOLD" waits until the server is
// told of a change to a watched file (a test's "disk-write" of a .c file sends one), so that a
// test decides what happens while a save waits for it; "fake/text" returns the document and
// "fake/crash" exits. It also asks to
// watch *.c files, keeps the watched-file and renamed-file notifications it gets for
// "fake/log", and answers the requests of highlights, lenses, links, folding and selection
// ranges, prepared renames, call and type hierarchies, range and on-type formatting and file
// renames, with simple rules written beside each. "fake/configuration" makes it ask the client
// for a section of its configuration, as pyright does, and "fake/configured" gives the answer.
#include "base/json.h"
#include "language/lsp.h"
#include "language/rpc.h"
#include "text/rope.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct Doc {
    char *uri;
    Rope text;
    i64 version;
} Doc;

static Array(Doc) g_docs;
static bool g_utf8 = true, g_full, g_pull;
static bool g_bare;            // --bare: only document sync, hover and diagnostics
static bool g_folders;         // --folders: takes workspace folders
static const char *g_tag = ""; // --tag NAME: in hovers and problems, to tell servers apart
static char *g_root;           // what initialize said
static ByteBuf g_log;          // notifications about files, one per line
static char *g_configured;     // the client's last answer to workspace/configuration
static Array(char *) g_held;   // formatting answers waiting for a change to a watched file

static Doc *doc_of(const JsonValue *params) {
    Str uri = json_str(json_path(params, "textDocument.uri"), S(""));
    if (!uri.len) uri = json_str(json_path(params, "item.uri"), S("")); // a hierarchy's
    for (usize i = 0; i < g_docs.len; i++)
        if (str_eq(str_from_cstr(g_docs.items[i].uri), uri)) return &g_docs.items[i];
    return NULL;
}

static void send_json(Str body) {
    ByteBuf out = {0};
    rpc_frame(&out, body);
    for (usize pos = 0; pos < out.len;) {
        ssize_t n = write(1, out.items + pos, out.len - pos);
        if (n <= 0) exit(1);
        pos += (usize)n;
    }
    array_free(&out);
}

static u32 offset_of(const Rope *text, const JsonValue *pos) {
    LspPos p;
    if (!lsp_parse_pos(pos, g_utf8, &p)) exit(3); // a malformed request is a client bug
    u32 offset = lsp_pos_offset(text, p);
    // Positions must be exact, not merely close: check the way back.
    u32 col = g_utf8 ? rope_offset_to_point(text, offset).col
                     : rope_offset_to_point_utf16(text, offset).col;
    if (col != p.col) exit(4);
    return offset;
}

static Str position(Arena *a, const Rope *text, u32 offset) {
    TextPoint p = rope_offset_to_point(text, offset);
    TextPointUtf16 q = rope_offset_to_point_utf16(text, offset);
    return str_fmt(a, "{\"line\":%u,\"character\":%u}", p.row, g_utf8 ? p.col : q.col);
}

static Str range(Arena *a, const Rope *text, u32 start, u32 end) {
    return str_fmt(a, "{\"start\":%.*s,\"end\":%.*s}", STR_ARG(position(a, text, start)),
                   STR_ARG(position(a, text, end)));
}

static bool is_word(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static Str word_at(Arena *a, const Rope *rope, u32 offset) {
    Str t = rope_to_str(rope, a);
    usize s = offset, e = offset;
    while (s > 0 && is_word(t.ptr[s - 1])) s--;
    while (e < t.len && is_word(t.ptr[e])) e++;
    return str_sub(t, s, e);
}

// The ranges of every `needle` in the text, formatted with fmt (one %.*s).
static Str each(Arena *a, const Rope *rope, Str needle, const char *before, const char *after) {
    Str t = rope_to_str(rope, a), out = S("");
    for (usize pos = 0; needle.len;) {
        usize at = str_find(str_sub(t, pos, t.len), needle);
        if (at == STR_NPOS) break;
        at += pos;
        pos = at + needle.len;
        out = str_fmt(a, "%.*s%s%s%.*s%s", STR_ARG(out), out.len ? "," : "", before,
                      STR_ARG(range(a, rope, (u32)at, (u32)pos)), after);
    }
    return out;
}

static Str problems(Arena *a, const Doc *d) {
    return each(a, &d->text, S("BAD"), str_cstr(a, str_fmt(a, "{\"range\":")),
                str_cstr(a, str_fmt(a,
                                    ",\"severity\":1,\"code\":\"bad\",\"message\":\"%sthis is "
                                    "bad\"}",
                                    g_tag)));
}

static void publish(Arena *a, const Doc *d) {
    if (g_pull) return;
    Str list = problems(a, d);
    send_json(str_fmt(a,
                      "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\","
                      "\"params\":{\"uri\":\"%s\",\"version\":%lld,\"diagnostics\":[%.*s]}}",
                      d->uri, (long long)d->version, STR_ARG(list)));
}

static void change(Doc *d, const JsonValue *params) {
    const JsonValue *list = json_get(params, "contentChanges");
    i64 version = json_int(json_path(params, "textDocument.version"), -1);
    if (version <= d->version) exit(5);
    d->version = version;
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *r = json_get(list->items[i], "range");
        Str text = json_str(json_get(list->items[i], "text"), S(""));
        if (r && g_full) exit(6);
        if (r)
            rope_replace(&d->text, offset_of(&d->text, json_get(r, "start")),
                         offset_of(&d->text, json_get(r, "end")), text);
        else
            rope_replace(&d->text, 0, rope_len(&d->text), text);
    }
}

static Str quoted(Arena *a, Str s) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, s);
    Str out = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

static Str format_edits(Arena *a, const Rope *rope) {
    Str t = rope_to_str(rope, a), out = S("");
    for (usize i = 0; i < t.len; i++) {
        usize e = i;
        while (e < t.len && t.ptr[e] == ' ') e++;
        if (e > i && (e == t.len || t.ptr[e] == '\n'))
            out = str_fmt(a, "%.*s%s{\"range\":%.*s,\"newText\":\"\"}", STR_ARG(out),
                          out.len ? "," : "", STR_ARG(range(a, rope, (u32)i, (u32)e)));
        if (e > i) i = e - 1;
    }
    return str_fmt(a, "[%.*s]", STR_ARG(out));
}

static Str answer(Arena *a, Str method, const JsonValue *params, Doc *d) {
    if (str_eq(method, S("initialize"))) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_begin_object(&w);
        json_key(&w, "root");
        json_write_value(&w, json_get(params, "rootUri"));
        json_key(&w, "path");
        json_write_value(&w, json_get(params, "rootPath"));
        json_key(&w, "folders");
        json_write_value(&w, json_get(params, "workspaceFolders"));
        json_end_object(&w);
        g_root = strndup((const char *)b.items, b.len);
        array_free(&b);
    }
    if (str_eq(method, S("fake/root"))) return str_from_cstr(g_root ? g_root : "null");
    if (str_eq(method, S("initialize")) && g_bare)
        return str_fmt(a,
                       "{\"capabilities\":{\"positionEncoding\":\"%s\",\"textDocumentSync\":"
                       "{\"openClose\":true,\"change\":2},\"hoverProvider\":true}}",
                       g_utf8 ? "utf-8" : "utf-16");
    if (str_eq(method, S("initialize")) && g_folders)
        return str_fmt(a,
                       "{\"capabilities\":{\"positionEncoding\":\"%s\",\"textDocumentSync\":"
                       "{\"openClose\":true,\"change\":2},\"hoverProvider\":true,"
                       "\"workspace\":{\"workspaceFolders\":{\"supported\":true,"
                       "\"changeNotifications\":true}}}}",
                       g_utf8 ? "utf-8" : "utf-16");
    if (str_eq(method, S("initialize")))
        return str_fmt(
            a,
            "{\"capabilities\":{%s\"positionEncoding\":\"%s\",\"textDocumentSync\":{\"openClose\":"
            "true,\"change\":%d},\"hoverProvider\":true,\"renameProvider\":{\"prepareProvider\":"
            "true},"
            "\"definitionProvider\":true,\"referencesProvider\":true,"
            "\"documentFormattingProvider\":true,\"codeActionProvider\":true,"
            "\"documentSymbolProvider\":true,\"inlayHintProvider\":true,"
            "\"executeCommandProvider\":{\"commands\":[\"shout\"]},"
            "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
            "\"completionProvider\":{\"triggerCharacters\":[\".\"],\"resolveProvider\":true},"
            "\"semanticTokensProvider\":{\"full\":true,\"legend\":{\"tokenTypes\":[\"macro\"],"
            "\"tokenModifiers\":[]}},\"documentHighlightProvider\":true,"
            "\"codeLensProvider\":{\"resolveProvider\":true},\"documentLinkProvider\":{},"
            "\"colorProvider\":true,\"linkedEditingRangeProvider\":true,"
            "\"inlineCompletionProvider\":{},"
            "\"foldingRangeProvider\":true,\"selectionRangeProvider\":true,"
            "\"callHierarchyProvider\":true,\"typeHierarchyProvider\":true,"
            "\"documentRangeFormattingProvider\":true,"
            "\"documentOnTypeFormattingProvider\":{\"firstTriggerCharacter\":\";\"},"
            "\"workspace\":{\"fileOperations\":{"
            "\"willRename\":{\"filters\":[{\"pattern\":{\"glob\":\"**/*.c\"}}]},"
            "\"didRename\":{\"filters\":[{\"pattern\":{\"glob\":\"**/*.c\"}}]}}}}}",
            g_pull ? "\"diagnosticProvider\":{\"identifier\":\"x\"}," : "",
            g_utf8 ? "utf-8" : "utf-16", g_full ? 1 : 2);
    if (str_eq(method, S("fake/configuration"))) {
        free(g_configured);
        g_configured = NULL;
        send_json(
            str_fmt(a,
                    "{\"jsonrpc\":\"2.0\",\"id\":\"cfg-1\",\"method\":"
                    "\"workspace/configuration\",\"params\":{\"items\":[{\"section\":%.*s}]}}",
                    STR_ARG(quoted(a, json_str(json_get(params, "section"), S(""))))));
        return S("null");
    }
    if (str_eq(method, S("fake/configured")))
        return str_fmt(a, "{\"answer\":%s}", g_configured ? g_configured : "null");
    if (str_eq(method, S("fake/log")))
        return str_fmt(a, "{\"log\":%.*s}",
                       STR_ARG(quoted(a, (Str){(const char *)g_log.items, g_log.len})));
    if (str_eq(method, S("codeLens/resolve")))
        return str_fmt(a,
                       "{\"range\":%s,\"command\":{\"title\":\"1 reference\","
                       "\"command\":\"shout\",\"arguments\":[\"%s\"]}}",
                       json_get(params, "range") ? "{\"start\":{\"line\":0,\"character\":0},"
                                                   "\"end\":{\"line\":0,\"character\":0}}"
                                                 : "null",
                       g_docs.len ? g_docs.items[0].uri : "");
    // Every open document gets a first line saying where the file went.
    if (str_eq(method, S("workspace/willRenameFiles"))) {
        Str to = json_str(json_path(json_at(json_get(params, "files"), 0), "newUri"), S(""));
        Str out = S("");
        for (usize i = 0; i < g_docs.len; i++)
            out = str_fmt(a,
                          "%.*s%s\"%s\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},"
                          "\"end\":{\"line\":0,\"character\":0}},\"newText\":%.*s}]",
                          STR_ARG(out), i ? "," : "", g_docs.items[i].uri,
                          STR_ARG(quoted(a, str_fmt(a, "// moved to %.*s\n", STR_ARG(to)))));
        return str_fmt(a, "{\"changes\":{%.*s}}", STR_ARG(out));
    }
    if (!d) return S("null");
    Str uri = str_from_cstr(d->uri);
    u32 at = json_get(params, "position") ? offset_of(&d->text, json_get(params, "position")) : 0;
    if (str_eq(method, S("fake/text")))
        return str_fmt(a, "{\"text\":%.*s}", STR_ARG(quoted(a, rope_to_str(&d->text, a))));
    if (str_eq(method, S("fake/crash"))) exit(9);
    if (str_eq(method, S("textDocument/diagnostic")))
        return str_fmt(a, "{\"kind\":\"full\",\"items\":[%.*s]}", STR_ARG(problems(a, d)));
    // What expert says about a module, to see Markdown laid out.
    if (str_eq(method, S("textDocument/hover")) && str_eq(word_at(a, &d->text, at), S("Jason")))
        return S("{\"contents\":{\"kind\":\"markdown\",\"value\":\"```elixir\\nJason\\n```\\n\\n"
                 "*module* [View on hexdocs](https://hexdocs.pm/jason/1.4.5/Jason.html)\\n\\n"
                 "**Application** jason\\n\\n### Documentation\\n\\n"
                 "A blazing fast JSON parser and generator in pure Elixir.\\n\\n"
                 "- `decode/2` reads\\n- `encode/2` writes\\n\\n"
                 "1. one\\n2. two\\n3. three\\n4. four\\n5. five\\n6. six\\n7. seven\\n"
                 "8. eight\\n9. nine\\n10. ten\\n11. eleven\\n12. twelve\\n13. thirteen\\n"
                 "14. fourteen\\n15. fifteen\\n16. the last line\"}}");
    if (str_eq(method, S("textDocument/hover")) && str_eq(word_at(a, &d->text, at), S("main"))) {
        // Markdown with code in the file's language and links: to a file beside it, to the web.
        Str dir = str_from_cstr(d->uri);
        while (dir.len && dir.ptr[dir.len - 1] != '/') dir.len--;
        return str_fmt(a,
                       "{\"contents\":{\"kind\":\"markdown\",\"value\":\"```\\nint main(void);"
                       "\\n```\\n\\nCalls [helper](%.*stwo.c#L2), see [the manual]"
                       "(https://example.com/manual).\"}}",
                       STR_ARG(dir));
    }
    if (str_eq(method, S("textDocument/hover")))
        return str_fmt(a, "{\"contents\":{\"kind\":\"plaintext\",\"value\":\"%sword %.*s\"}}",
                       g_tag, STR_ARG(word_at(a, &d->text, at)));
    // A server with a tag offers one word of its own, so two servers' menus can be told apart.
    if (str_eq(method, S("textDocument/completion")) && g_tag[0])
        return str_fmt(
            a, "{\"isIncomplete\":false,\"items\":[{\"label\":\"%scosine\",\"kind\":3}]}", g_tag);
    if (str_eq(method, S("textDocument/completion"))) {
        u32 start = at - (u32)word_at(a, &d->text, at).len;
        Str r = range(a, &d->text, start, at);
        return str_fmt(a,
                       "{\"isIncomplete\":false,\"items\":["
                       "{\"label\":\" compute(int a, int b)\",\"filterText\":\"compute\","
                       "\"kind\":3,\"detail\":\"int\",\"insertTextFormat\":2,\"textEdit\":"
                       "{\"range\":%.*s,\"newText\":\"compute(${1:int a}, ${2:int b})$0\"},"
                       "\"additionalTextEdits\":[{\"range\":{\"start\":{\"line\":0,\"character\":"
                       "0},\"end\":{\"line\":0,\"character\":0}},\"newText\":\"// added\\n\"}]},"
                       "{\"label\":\"counter\",\"kind\":6},{\"label\":\"zebra\",\"kind\":6}]}",
                       STR_ARG(r));
    }
    if (str_eq(method, S("textDocument/signatureHelp")))
        return S("{\"signatures\":[{\"label\":\"compute(int a, int b)\",\"parameters\":["
                 "{\"label\":[8,13]},{\"label\":[15,20]}]}],\"activeParameter\":1}");
    if (str_eq(method, S("textDocument/definition")) ||
        str_eq(method, S("textDocument/references"))) {
        Str list = each(a, &d->text, word_at(a, &d->text, at),
                        str_cstr(a, str_fmt(a, "{\"uri\":\"%.*s\",\"range\":", STR_ARG(uri))), "}");
        return str_fmt(a, "[%.*s]", STR_ARG(list));
    }
    if (str_eq(method, S("textDocument/rename"))) {
        Str word = word_at(a, &d->text, at), name = json_str(json_get(params, "newName"), S(""));
        Str out = S("");
        const char *tail = str_cstr(a, str_fmt(a, ",\"newText\":%.*s}", STR_ARG(quoted(a, name))));
        for (usize i = 0; i < g_docs.len; i++)
            out = str_fmt(a,
                          "%.*s%s{\"textDocument\":{\"uri\":\"%s\",\"version\":%lld},\"edits\":["
                          "%.*s]}",
                          STR_ARG(out), i ? "," : "", g_docs.items[i].uri,
                          (long long)g_docs.items[i].version,
                          STR_ARG(each(a, &g_docs.items[i].text, word, "{\"range\":", tail)));
        return str_fmt(a, "{\"documentChanges\":[%.*s]}", STR_ARG(out));
    }
    if (str_eq(method, S("textDocument/formatting"))) return format_edits(a, &d->text);
    if (str_eq(method, S("textDocument/codeAction"))) {
        u32 count = 0;
        const JsonValue *diags = json_path(params, "context.diagnostics");
        if (diags) count = diags->item_count;
        Str fixes = each(a, &d->text, S("BAD"), "{\"range\":", ",\"newText\":\"GOOD\"}");
        // A refactoring that makes a file, writes it, renames old.c and deletes stale.c, all
        // in the folder of the document.
        Str dir = uri;
        while (dir.len && dir.ptr[dir.len - 1] != '/') dir.len--;
        if (dir.len) dir.len--;
        Str files =
            str_fmt(a,
                    "{\"kind\":\"create\",\"uri\":\"%.*s/moved.c\"},"
                    "{\"textDocument\":{\"uri\":\"%.*s/moved.c\",\"version\":null},\"edits\":[{"
                    "\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,"
                    "\"character\":0}},\"newText\":\"int moved;\\n\"}]},"
                    "{\"kind\":\"rename\",\"oldUri\":\"%.*s/old.c\",\"newUri\":\"%.*s/renamed.c\"},"
                    "{\"kind\":\"delete\",\"uri\":\"%.*s/stale.c\"}",
                    STR_ARG(dir), STR_ARG(dir), STR_ARG(dir), STR_ARG(dir), STR_ARG(dir));
        return str_fmt(a,
                       "[{\"title\":\"%sFix %u\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{"
                       "\"%.*s\":[%.*s]}}},{\"title\":\"Shout\",\"command\":\"shout\","
                       "\"arguments\":[\"%.*s\"]},{\"title\":\"Move to a new file\","
                       "\"kind\":\"refactor.move\",\"edit\":{\"documentChanges\":[%.*s]}}]",
                       g_tag, count, STR_ARG(uri), STR_ARG(fixes), STR_ARG(uri), STR_ARG(files));
    }
    if (str_eq(method, S("textDocument/documentSymbol")))
        return str_fmt(a,
                       "[{\"name\":\"outer\",\"kind\":5,\"range\":%.*s,\"selectionRange\":%.*s,"
                       "\"children\":[{\"name\":\"inner\",\"kind\":6,\"selectionRange\":%.*s}]}]",
                       STR_ARG(range(a, &d->text, 0, 0)), STR_ARG(range(a, &d->text, 0, 0)),
                       STR_ARG(range(a, &d->text, 0, 0)));
    if (str_eq(method, S("textDocument/inlayHint"))) {
        Str list =
            each(a, &d->text, S("("), "{\"label\":\"n:\",\"paddingRight\":true,\"position\":", "}");
        // A hint wants a point, not a range: take the end of each.
        JsonValue *v = json_parse(a, str_fmt(a, "[%.*s]", STR_ARG(list)), NULL);
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        for (u32 i = 0; i < v->item_count; i++)
            for (u32 k = 0; k < v->items[i]->member_count; k++)
                if (str_eq(v->items[i]->members[k].key, S("position")))
                    v->items[i]->members[k].value = json_get(v->items[i]->members[k].value, "end");
        json_write_value(&w, v);
        Str out = str_dup(a, (Str){(const char *)b.items, b.len});
        array_free(&b);
        return out;
    }
    Str word = word_at(a, &d->text, at);
    u32 word_start = at;
    while (word_start > 0 && word_start - 1 < rope_len(&d->text)) {
        char c;
        rope_read(&d->text, word_start - 1, word_start, &c);
        if (!is_word(c)) break;
        word_start--;
    }
    Str word_range = range(a, &d->text, word_start, word_start + (u32)word.len);
    // Every use of the word under the cursor, the first one written to.
    if (str_eq(method, S("textDocument/documentHighlight"))) {
        Str list = each(a, &d->text, word, "{\"range\":", ",\"kind\":2}");
        return str_fmt(a, "[%.*s]", STR_ARG(list));
    }
    // A lens on every "int", resolved later to a command.
    if (str_eq(method, S("textDocument/codeLens"))) {
        Str list = each(a, &d->text, S("int "), "{\"range\":", ",\"data\":7}");
        return str_fmt(a, "[%.*s]", STR_ARG(list));
    }
    // Every "LINK" leads to two.c.
    if (str_eq(method, S("textDocument/documentLink"))) {
        Str list = each(a, &d->text, S("LINK"),
                        "{\"range\":", ",\"target\":\"file:///tmp/two.c\",\"tooltip\":\"two\"}");
        return str_fmt(a, "[%.*s]", STR_ARG(list));
    }
    // Every "#" followed by six hexadecimal digits is a color.
    if (str_eq(method, S("textDocument/documentColor"))) {
        Str t = rope_to_str(&d->text, a), out = S("");
        for (usize i = 0; i + 7 <= t.len; i++) {
            u32 v[6], k = 0;
            for (; t.ptr[i] == '#' && k < 6; k++) {
                char c = t.ptr[i + 1 + k];
                if (c >= '0' && c <= '9')
                    v[k] = (u32)(c - '0');
                else if (c >= 'a' && c <= 'f')
                    v[k] = (u32)(c - 'a') + 10;
                else
                    break;
            }
            if (k < 6) continue;
            out = str_fmt(
                a,
                "%.*s%s{\"range\":%.*s,\"color\":{\"red\":%g,\"green\":%g,"
                "\"blue\":%g,\"alpha\":1}}",
                STR_ARG(out), out.len ? "," : "", STR_ARG(range(a, &d->text, (u32)i, (u32)i + 7)),
                (v[0] * 16 + v[1]) / 255.0, (v[2] * 16 + v[3]) / 255.0, (v[4] * 16 + v[5]) / 255.0);
        }
        return str_fmt(a, "[%.*s]", STR_ARG(out));
    }
    // A word that starts with "twin" is linked to its other occurrences.
    if (str_eq(method, S("textDocument/linkedEditingRange"))) {
        Str twin = word_at(a, &d->text, at);
        if (!str_starts_with(twin, S("twin"))) return S("null");
        return str_fmt(a, "{\"ranges\":[%.*s]}", STR_ARG(each(a, &d->text, twin, "", "")));
    }
    // After "inl:" the rest of the line is offered, as a replacement of the word typed.
    if (str_eq(method, S("textDocument/inlineCompletion"))) {
        if (at < 4 || !str_eq(str_sub(rope_to_str(&d->text, a), at - 4, at), S("inl:")))
            return S("[]");
        return str_fmt(a, "{\"items\":[{\"insertText\":\"inl: by the server\",\"range\":%.*s}]}",
                       STR_ARG(range(a, &d->text, at - 4, at)));
    }
    // From each "{" to the next "}".
    if (str_eq(method, S("textDocument/foldingRange"))) {
        Str t = rope_to_str(&d->text, a), out = S("");
        for (usize i = 0; i < t.len; i++) {
            if (t.ptr[i] != '{') continue;
            usize close = str_find_char(str_sub(t, i, t.len), '}');
            if (close == STR_NPOS) break;
            out = str_fmt(a, "%.*s%s{\"startLine\":%u,\"endLine\":%u}", STR_ARG(out),
                          out.len ? "," : "", rope_offset_to_point(&d->text, (u32)i).row,
                          rope_offset_to_point(&d->text, (u32)(i + close)).row);
        }
        return str_fmt(a, "[%.*s]", STR_ARG(out));
    }
    // The word, its line, then the whole text.
    if (str_eq(method, S("textDocument/selectionRange"))) {
        const JsonValue *pos = json_at(json_get(params, "positions"), 0);
        u32 o = offset_of(&d->text, pos);
        Str w = word_at(a, &d->text, o);
        u32 ws = o;
        Str t = rope_to_str(&d->text, a);
        while (ws > 0 && is_word(t.ptr[ws - 1])) ws--;
        u32 row = rope_offset_to_point(&d->text, o).row;
        return str_fmt(a,
                       "[{\"range\":%.*s,\"parent\":{\"range\":%.*s,\"parent\":{\"range\":%.*s}}}]",
                       STR_ARG(range(a, &d->text, ws, ws + (u32)w.len)),
                       STR_ARG(range(a, &d->text, rope_line_start(&d->text, row),
                                     rope_line_end(&d->text, row))),
                       STR_ARG(range(a, &d->text, 0, rope_len(&d->text))));
    }
    // Names only, not "int".
    if (str_eq(method, S("textDocument/prepareRename"))) {
        if (!word.len || str_eq(word, S("int"))) return S("null");
        return str_fmt(a, "{\"range\":%.*s,\"placeholder\":%.*s}", STR_ARG(word_range),
                       STR_ARG(quoted(a, word)));
    }
    // The word as an item; it is called from "main" and calls "helper"; its supertype is
    // "Base" and its subtype "Derived", wherever those are in the text.
    if (str_eq(method, S("textDocument/prepareCallHierarchy")) ||
        str_eq(method, S("textDocument/prepareTypeHierarchy"))) {
        if (!word.len) return S("null");
        return str_fmt(a,
                       "[{\"name\":%.*s,\"kind\":12,\"uri\":\"%.*s\",\"range\":%.*s,"
                       "\"selectionRange\":%.*s,\"data\":1}]",
                       STR_ARG(quoted(a, word)), STR_ARG(uri), STR_ARG(word_range),
                       STR_ARG(word_range));
    }
    if (str_eq(method, S("callHierarchy/incomingCalls")) ||
        str_eq(method, S("callHierarchy/outgoingCalls")) ||
        str_eq(method, S("typeHierarchy/supertypes")) ||
        str_eq(method, S("typeHierarchy/subtypes"))) {
        bool in = str_ends_with(method, S("incomingCalls")),
             out = str_ends_with(method, S("outgoingCalls"));
        Str name = in                                       ? S("main")
                   : out                                    ? S("helper")
                   : str_ends_with(method, S("supertypes")) ? S("Base")
                                                            : S("Derived");
        Str t = rope_to_str(&d->text, a);
        usize found = str_find(t, name);
        if (found == STR_NPOS) return S("[]");
        Str r = range(a, &d->text, (u32)found, (u32)(found + name.len));
        Str item = str_fmt(a,
                           "{\"name\":\"%.*s\",\"kind\":12,\"detail\":\"d\",\"uri\":\"%.*s\","
                           "\"range\":%.*s,\"selectionRange\":%.*s}",
                           STR_ARG(name), STR_ARG(uri), STR_ARG(r), STR_ARG(r));
        if (!in && !out) return str_fmt(a, "[%.*s]", STR_ARG(item));
        return str_fmt(a, "[{\"%s\":%.*s,\"fromRanges\":[%.*s]}]", in ? "from" : "to",
                       STR_ARG(item), STR_ARG(r));
    }
    // Trailing spaces, only those of the range.
    if (str_eq(method, S("textDocument/rangeFormatting")) ||
        str_eq(method, S("textDocument/onTypeFormatting"))) {
        u32 lo, hi;
        if (json_get(params, "range")) {
            lo = offset_of(&d->text, json_path(params, "range.start"));
            hi = offset_of(&d->text, json_path(params, "range.end"));
        } else { // the line of the character typed
            u32 row = rope_offset_to_point(&d->text, at).row;
            lo = rope_line_start(&d->text, row);
            hi = rope_line_end(&d->text, row);
        }
        JsonValue *all = json_parse(a, format_edits(a, &d->text), NULL);
        Str out = S("");
        for (u32 i = 0; all && i < all->item_count; i++) {
            u32 s0 = offset_of(&d->text, json_path(all->items[i], "range.start"));
            if (s0 < lo || s0 > hi) continue;
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            json_write_value(&w, all->items[i]);
            out = str_fmt(a, "%.*s%s%.*s", STR_ARG(out), out.len ? "," : "", (int)b.len,
                          (const char *)b.items);
            array_free(&b);
        }
        return str_fmt(a, "[%.*s]", STR_ARG(out));
    }
    if (str_eq(method, S("textDocument/semanticTokens/full"))) {
        // Every "MACRO".
        Str t = rope_to_str(&d->text, a), out = S("");
        TextPoint last = {0, 0};
        for (usize pos = 0;;) {
            usize found = str_find(str_sub(t, pos, t.len), S("MACRO"));
            if (found == STR_NPOS) break;
            pos += found;
            TextPoint p = rope_offset_to_point(&d->text, (u32)pos);
            if (!g_utf8) p.col = rope_offset_to_point_utf16(&d->text, (u32)pos).col;
            out = str_fmt(a, "%.*s%s%u,%u,5,0,0", STR_ARG(out), out.len ? "," : "",
                          p.row - last.row, p.row == last.row ? p.col - last.col : p.col);
            last = p;
            pos += 5;
        }
        return str_fmt(a, "{\"data\":[%.*s]}", STR_ARG(out));
    }
    return S("null");
}

static void handle(Arena *a, const JsonValue *v) {
    Str method = json_str(json_get(v, "method"), S(""));
    const JsonValue *params = json_get(v, "params"), *id = json_get(v, "id");
    if (!method.len) {
        // The answer to a request of this server's own.
        if (str_eq(json_str(id, S("")), S("cfg-1")) && json_get(v, "result")) {
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            json_write_value(&w, json_get(v, "result"));
            array_push(&b, 0);
            free(g_configured);
            g_configured = strdup((const char *)b.items);
            array_free(&b);
        }
        return;
    }
    if (str_eq(method, S("exit"))) exit(0);
    // Asks to be told about C files, as rust-analyzer and pyright ask about theirs.
    if (str_eq(method, S("initialized"))) {
        send_json(S("{\"jsonrpc\":\"2.0\",\"id\":\"reg-1\",\"method\":"
                    "\"client/registerCapability\",\"params\":{\"registrations\":[{\"id\":"
                    "\"w\",\"method\":\"workspace/didChangeWatchedFiles\",\"registerOptions\":"
                    "{\"watchers\":[{\"globPattern\":\"**/*.c\"},{\"globPattern\":{"
                    "\"baseUri\":\"file:///tmp\",\"pattern\":\"*.h\"},\"kind\":4}]}}]}}"));
        return;
    }
    if (str_eq(method, S("workspace/didChangeWatchedFiles")) ||
        str_eq(method, S("workspace/didRenameFiles")) ||
        str_eq(method, S("workspace/didChangeConfiguration")) ||
        str_eq(method, S("workspace/didChangeWorkspaceFolders"))) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_write_value(&w, params);
        array_append(&g_log, (const u8 *)method.ptr + 10, method.len - 10);
        array_push(&g_log, ' ');
        array_append(&g_log, b.items, b.len);
        array_push(&g_log, '\n');
        array_free(&b);
        if (str_eq(method, S("workspace/didChangeWatchedFiles"))) {
            for (usize i = 0; i < g_held.len; i++) {
                send_json(str_from_cstr(g_held.items[i]));
                free(g_held.items[i]);
            }
            g_held.len = 0;
        }
        return;
    }
    if (str_eq(method, S("textDocument/didOpen"))) {
        const JsonValue *td = json_get(params, "textDocument");
        Doc d = {.uri = str_cstr(a, json_str(json_get(td, "uri"), S(""))),
                 .text = rope_from_str(json_str(json_get(td, "text"), S(""))),
                 .version = json_int(json_get(td, "version"), 0)};
        if (doc_of(params)) exit(7); // opened twice
        // The protocol requires the language; a server may not guess it from the name.
        if (!json_str(json_get(td, "languageId"), S("")).len) exit(10);
        d.uri = strdup(d.uri);
        array_push(&g_docs, d);
        publish(a, &array_last(&g_docs));
        return;
    }
    Doc *d = doc_of(params);
    if (str_eq(method, S("textDocument/didChange"))) {
        if (!d) exit(8);
        change(d, params);
        publish(a, d);
        return;
    }
    if (str_eq(method, S("textDocument/didClose")) && d) {
        rope_free(&d->text);
        free(d->uri);
        array_remove(&g_docs, (usize)(d - g_docs.items));
        return;
    }
    if (!id) return;
    if (str_eq(method, S("workspace/executeCommand"))) {
        // The effect of a command arrives as a request for an edit.
        Str uri = json_str(json_at(json_get(params, "arguments"), 0), S(""));
        send_json(str_fmt(a,
                          "{\"jsonrpc\":\"2.0\",\"id\":\"edit-1\",\"method\":\"workspace/"
                          "applyEdit\",\"params\":{\"edit\":{\"changes\":{\"%.*s\":[{\"range\":{"
                          "\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,"
                          "\"character\":0}},\"newText\":\"LOUD \"}]}}}}",
                          STR_ARG(uri)));
    }
    Str result = answer(a, method, params, d);
    Str reply = str_fmt(a, "{\"jsonrpc\":\"2.0\",\"id\":%lld,\"result\":%.*s}",
                        (long long)json_int(id, 0), STR_ARG(result));
    if (d && str_eq(method, S("textDocument/formatting")) &&
        str_find(rope_to_str(&d->text, a), S("HOLD")) != STR_NPOS)
        array_push(&g_held, strndup(reply.ptr, reply.len));
    else
        send_json(reply);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--utf16")) g_utf8 = false;
        if (!strcmp(argv[i], "--full")) g_full = true;
        if (!strcmp(argv[i], "--pull")) g_pull = true; // problems only when asked
        if (!strcmp(argv[i], "--bare")) g_bare = true;
        if (!strcmp(argv[i], "--folders")) g_folders = true;
        if (!strcmp(argv[i], "--tag") && i + 1 < argc) g_tag = argv[++i];
    }
    ByteBuf in = {0};
    static u8 chunk[65536];
    for (ssize_t n; (n = read(0, chunk, sizeof chunk)) > 0;) {
        array_append(&in, chunk, (usize)n);
        usize pos = 0;
        Str body;
        int got;
        while ((got = rpc_next(&in, &pos, &body)) > 0) {
            Arena *a = arena_new(0);
            const JsonValue *v = json_parse(a, str_dup(a, body), NULL);
            if (!v) exit(2);
            handle(a, v);
            arena_free(a);
        }
        if (got < 0) exit(2);
        memmove(in.items, in.items + pos, in.len - pos);
        in.len -= pos;
    }
    return 0;
}
