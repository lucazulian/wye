// `make lsp`: the language server client against a real clangd on Wye's own sources:
// completion, diagnostics and rename (and the rest while we are there).
// Nothing is written to the sources: edits stay in memory.
//
//   lsp_check PROJECT_ROOT      (needs compile_commands.json in the root)
#include "language/lsp.h"
#include "platform/os.h"
#include "text/document.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define NO_EXTRA ((LspExtra){0})

static LspManager *g_mgr;
static Arena *g_arena;
static LspReply g_reply;
static u32 g_replies, g_failures, g_count;
static u64 g_sent;

static void message(void *user, Str text) {
    printf("  [server] %.*s\n", STR_ARG(text));
}

static void on_reply(void *user, u64 tag, LspReply *reply) {
    arena_free(g_reply.arena);
    g_reply = *reply;
    g_reply.error = str_dup(g_arena, reply->error);
    g_reply.arena = lsp_reply_keep(reply);
    LspCompletionItem *items;
    bool incomplete;
    // Positions need the snapshot, which lives only as long as the callback.
    g_count = tag == 1 ? lsp_parse_completion(&g_reply, g_arena, &items, &incomplete) : 0;
    LspToken *tokens;
    LspHint *hints;
    if (tag == 2) g_count = lsp_parse_tokens(&g_reply, g_arena, &tokens);
    if (tag == 3) g_count = lsp_parse_hints(&g_reply, g_arena, &hints);
    g_replies++;
}

static bool wait_for(u32 seconds, bool (*done)(void *), void *arg) {
    for (u64 end = os_now_ns() + seconds * 1000000000ull; os_now_ns() < end;) {
        lsp_poll(g_mgr);
        if (done(arg)) return true;
        os_sleep_ms(1);
    }
    return false;
}

static bool has_reply(void *arg) {
    return g_replies > *(u32 *)arg;
}
static bool is_ready(void *doc) {
    return lsp_doc_ready(doc);
}
static bool has_error(void *doc) {
    u32 errors, warnings;
    lsp_diagnostic_counts(doc, &errors, &warnings);
    return errors > 0;
}
static bool no_error(void *doc) {
    return !has_error(doc);
}

static void ask(u64 id) {
    u32 before = g_replies - (id ? 0 : 1);
    g_sent = os_now_ns();
    if (!id || !wait_for(120, has_reply, &before)) g_reply.result = NULL, g_count = 0;
}

static void check(bool ok, const char *what, u32 n) {
    printf("%s  %-34s %6u   %.0f ms\n", ok ? "ok  " : "FAIL", what, n,
           (f64)(os_now_ns() - g_sent) / 1e6);
    g_failures += !ok;
}

static u32 find(const Document *doc, const char *needle) {
    usize at = str_find(rope_to_str(buf_text(doc->buf), g_arena), str_from_cstr(needle));
    if (at == STR_NPOS) {
        printf("cannot find \"%s\"\n", needle);
        exit(1);
    }
    return (u32)at;
}

int main(int argc, char **argv) {
    char root[PATH_MAX];
    if (!realpath(argc > 1 ? argv[1] : ".", root)) {
        perror("project root");
        return 1;
    }
    g_arena = arena_new(0);
    char *path = str_cstr(g_arena, str_fmt(g_arena, "%s/src/text/rope.c", root));
    Document *doc = doc_open(1, path);
    if (!doc) {
        printf("cannot open %s\n", path);
        arena_free(g_arena);
        return 1;
    }
    g_mgr = lsp_new((LspHost){.message = message}, root, NULL, NULL);
    LspDoc *ld = lsp_doc_open(g_mgr, S("c"), path, doc->buf);
    if (!ld) {
        printf("clangd is not installed\n");
        lsp_free(g_mgr);
        doc_free(doc);
        arena_free(g_arena);
        return 1;
    }
    g_sent = os_now_ns();
    check(wait_for(30, is_ready, ld), "initialize", lsp_doc_utf8(ld));

    // Completion, right after typing a prefix.
    u32 at = find(doc, "u32 rope_len(");
    buf_edit(doc->buf, at, at, S("static void probe(Rope *r) { rope_cl }\n"));
    ask(lsp_request_at(ld, "textDocument/completion", at + 36, NO_EXTRA, on_reply, NULL, 1));
    check(g_count >= 2, "completion of rope_cl", g_count);
    LspSignature sig = {0};
    u32 call = find(doc, "rope_cl }");
    buf_edit(doc->buf, call, call + 7, S("rope_clip(r, 0, true);"));
    ask(lsp_request_at(ld, "textDocument/signatureHelp", call + 13, NO_EXTRA, on_reply, NULL, 0));
    bool parsed = lsp_parse_signature(g_reply.result, g_arena, &sig);
    check(parsed, "signature help", sig.count);

    // Diagnostics: an error appears, and goes away with its cause.
    buf_edit(doc->buf, call, call, S("undeclared_thing(; "));
    g_sent = os_now_ns();
    check(wait_for(60, has_error, ld), "diagnostics appear", 1);
    buf_edit(doc->buf, at, find(doc, "u32 rope_len("), S(""));
    g_sent = os_now_ns();
    check(wait_for(60, no_error, ld), "diagnostics clear", 0);
    check(!doc_is_dirty(doc) || buf_len(doc->buf) == doc->disk_size, "text back to the file", 0);

    at = find(doc, "rope_clone(const");
    ask(lsp_request_at(ld, "textDocument/hover", at, NO_EXTRA, on_reply, NULL, 0));
    Str hover = lsp_parse_markup(json_get(g_reply.result, "contents"), g_arena);
    check(str_find(hover, S("rope_clone")) != STR_NPOS, "hover", (u32)hover.len);
    LspLocation *loc;
    ask(lsp_request_at(ld, "textDocument/definition", at, NO_EXTRA, on_reply, NULL, 0));
    u32 n = lsp_parse_locations(ld, g_reply.result, g_arena, &loc);
    check(n == 1 && str_ends_with(loc[0].path, S("rope.h")), "definition", n);
    LspSymbol *sym;
    ask(lsp_request_doc(ld, "textDocument/documentSymbol", NO_EXTRA, on_reply, NULL, 0));
    n = lsp_parse_symbols(ld, g_reply.result, g_arena, &sym);
    check(n > 30, "document symbols", n);
    ask(lsp_request_doc(ld, "textDocument/semanticTokens/full", NO_EXTRA, on_reply, NULL, 2));
    check(g_count > 500, "semantic tokens", g_count);
    ask(lsp_request_range(ld, "textDocument/inlayHint", 0, buf_len(doc->buf), NO_EXTRA, on_reply,
                          NULL, 3));
    check(g_count > 10, "inlay hints", g_count);
    ask(lsp_request_doc(ld, "textDocument/formatting",
                        (LspExtra){"options", S("{\"tabSize\":4,\"insertSpaces\":true}")}, on_reply,
                        NULL, 0));
    check(g_reply.error.len == 0, "formatting", g_reply.result ? g_reply.result->item_count : 0);

    // Rename needs clangd's index of the whole project: give it time to grow,
    // it is done when two answers in a row agree.
    u32 files = 0, edits = 0, last = 0;
    g_sent = os_now_ns();
    u64 start = g_sent;
    for (int tries = 0; tries < 60 && (files < 6 || edits != last); tries++) {
        last = edits;
        ask(lsp_request_at(ld, "textDocument/rename", at, (LspExtra){"newName", S("\"rope_copy\"")},
                           on_reply, NULL, 0));
        LspWorkspaceEdit we = {0};
        lsp_parse_workspace_edit(g_reply.result, lsp_doc_utf8(ld), g_arena, &we);
        files = we.count;
        edits = 0;
        for (u32 i = 0; i < we.count; i++) {
            // Every edit must land on the old name, in every file.
            Document *d = doc_open(1, str_cstr(g_arena, we.files[i].path));
            Replacement *r;
            bool ok = d && lsp_resolve_edits(buf_text(d->buf), we.files[i].edits, we.files[i].count,
                                             g_arena, &r);
            Str text = ok ? rope_to_str(buf_text(d->buf), g_arena) : S("");
            for (u32 k = 0; ok && k < we.files[i].count; k++, edits++)
                ok = str_eq(str_sub(text, r[k].start, r[k].end), S("rope_clone"));
            if (!ok) {
                printf("FAIL  bad rename edit in %.*s\n", STR_ARG(we.files[i].path));
                g_failures++;
            }
            doc_free(d);
        }
        if (files < 6 || edits != last) os_sleep_ms(1000);
    }
    g_sent = start;
    check(files >= 6, "rename rope_clone, files", files);
    check(edits > files, "rename rope_clone, places", edits);
    lsp_doc_close(ld);
    lsp_free(g_mgr);
    doc_free(doc);
    arena_free(g_reply.arena);
    arena_free(g_arena);
    printf(g_failures ? "%u checks failed\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
