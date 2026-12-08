// A small language server for the tests. It keeps each document by applying
// the changes it is sent, so the tests can ask for its copy and compare.
//
//   fake_lsp [--utf16] [--full]
//
// Every "BAD" is an error; hover returns the word; completion offers a few
// items; rename replaces a word in every open document; formatting strips
// trailing spaces; "fake/text" returns the document and "fake/crash" exits.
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

static Doc *doc_of(const JsonValue *params) {
    Str uri = json_str(json_path(params, "textDocument.uri"), S(""));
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
    return each(a, &d->text, S("BAD"),
                "{\"range\":", ",\"severity\":1,\"code\":\"bad\",\"message\":\"this is bad\"}");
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
    if (str_eq(method, S("initialize")))
        return str_fmt(
            a,
            "{\"capabilities\":{%s\"positionEncoding\":\"%s\",\"textDocumentSync\":{\"openClose\":"
            "true,\"change\":%d},\"hoverProvider\":true,\"renameProvider\":true,"
            "\"definitionProvider\":true,\"referencesProvider\":true,"
            "\"documentFormattingProvider\":true,\"codeActionProvider\":true,"
            "\"documentSymbolProvider\":true,\"inlayHintProvider\":true,"
            "\"executeCommandProvider\":{\"commands\":[\"shout\"]},"
            "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
            "\"completionProvider\":{\"triggerCharacters\":[\".\"],\"resolveProvider\":true},"
            "\"semanticTokensProvider\":{\"full\":true,\"legend\":{\"tokenTypes\":[\"macro\"],"
            "\"tokenModifiers\":[]}}}}",
            g_pull ? "\"diagnosticProvider\":{\"identifier\":\"x\"}," : "",
            g_utf8 ? "utf-8" : "utf-16", g_full ? 1 : 2);
    if (!d) return S("null");
    Str uri = str_from_cstr(d->uri);
    u32 at = json_get(params, "position") ? offset_of(&d->text, json_get(params, "position")) : 0;
    if (str_eq(method, S("fake/text")))
        return str_fmt(a, "{\"text\":%.*s}", STR_ARG(quoted(a, rope_to_str(&d->text, a))));
    if (str_eq(method, S("fake/crash"))) exit(9);
    if (str_eq(method, S("textDocument/diagnostic")))
        return str_fmt(a, "{\"kind\":\"full\",\"items\":[%.*s]}", STR_ARG(problems(a, d)));
    // What elixir-ls says about a module, to see Markdown laid out.
    if (str_eq(method, S("textDocument/hover")) && str_eq(word_at(a, &d->text, at), S("Jason")))
        return S("{\"contents\":{\"kind\":\"markdown\",\"value\":\"```elixir\\nJason\\n```\\n\\n"
                 "*module* [View on hexdocs](https://hexdocs.pm/jason/1.4.5/Jason.html)\\n\\n"
                 "**Application** jason\\n\\n### Documentation\\n\\n"
                 "A blazing fast JSON parser and generator in pure Elixir.\\n\\n"
                 "- `decode/2` reads\\n- `encode/2` writes\\n\\n"
                 "1. one\\n2. two\\n3. three\\n4. four\\n5. five\\n6. six\\n7. seven\\n"
                 "8. eight\\n9. nine\\n10. ten\\n11. eleven\\n12. twelve\\n13. thirteen\\n"
                 "14. fourteen\\n15. fifteen\\n16. the last line\"}}");
    if (str_eq(method, S("textDocument/hover")))
        return str_fmt(a, "{\"contents\":{\"kind\":\"plaintext\",\"value\":\"word %.*s\"}}",
                       STR_ARG(word_at(a, &d->text, at)));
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
        return str_fmt(a,
                       "[{\"title\":\"Fix %u\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{"
                       "\"%.*s\":[%.*s]}}},{\"title\":\"Shout\",\"command\":\"shout\","
                       "\"arguments\":[\"%.*s\"]}]",
                       count, STR_ARG(uri), STR_ARG(fixes), STR_ARG(uri));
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
    if (!method.len) return;
    if (str_eq(method, S("exit"))) exit(0);
    if (str_eq(method, S("textDocument/didOpen"))) {
        const JsonValue *td = json_get(params, "textDocument");
        Doc d = {.uri = str_cstr(a, json_str(json_get(td, "uri"), S(""))),
                 .text = rope_from_str(json_str(json_get(td, "text"), S(""))),
                 .version = json_int(json_get(td, "version"), 0)};
        if (doc_of(params)) exit(7); // opened twice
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
    send_json(str_fmt(a, "{\"jsonrpc\":\"2.0\",\"id\":%lld,\"result\":%.*s}",
                      (long long)json_int(id, 0), STR_ARG(result)));
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--utf16")) g_utf8 = false;
        if (!strcmp(argv[i], "--full")) g_full = true;
        if (!strcmp(argv[i], "--pull")) g_pull = true; // problems only when asked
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
