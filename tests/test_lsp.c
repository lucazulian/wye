// The LSP client against tests/fake_lsp.c, run as a real child process.
#include "test.h"

#include "base/rng.h"
#include "base/sha256.h"
#include "editor/editor.h"
#include "language/install.h"
#include "language/lsp.h"
#include "language/rpc.h"
#include "platform/os.h"
#include "text/patch.h"

#include <stdlib.h>
#include <unistd.h>

typedef struct Fixture {
    LspManager *mgr;
    ThreadPool *pool;
    Arena *arena;
    Buffer *buf, *buf2;
    LspDoc *doc, *doc2;
    // The last reply, kept alive by `kept`.
    LspReply reply;
    Arena *kept;
    u32 replies, messages;
} Fixture;

static void on_message(void *user, Str text) {
    UNUSED(text);
    ((Fixture *)user)->messages++;
}

static bool on_apply(void *user, const LspWorkspaceEdit *edit) {
    Fixture *f = user;
    for (u32 i = 0; i < edit->count; i++) {
        Replacement *r;
        if (!lsp_resolve_edits(buf_text(f->buf), edit->files[i].edits, edit->files[i].count,
                               f->arena, &r))
            return false;
        for (u32 k = edit->files[i].count; k-- > 0;)
            buf_edit(f->buf, r[k].start, r[k].end, r[k].text);
    }
    return true;
}

static void on_reply(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    Fixture *f = user;
    f->replies++;
    if (f->kept) arena_free(f->kept);
    f->reply = *reply;
    f->reply.error = str_dup(f->arena, reply->error);
    f->kept = lsp_reply_keep(reply);
}

static Fixture *setup(const char *flag, Str text) {
    Fixture *f = calloc(1, sizeof *f);
    f->arena = arena_new(0);
    f->pool = pool_new(1);
    f->mgr = lsp_new((LspHost){.user = f, .message = on_message, .apply_edit = on_apply}, "/tmp",
                     NULL, f->pool);
    Str config = str_fmt(f->arena, "{\"c\":{\"command\":[\"%s\",\"%s\"]}}", WYE_FAKE_LSP, flag);
    CHECK(lsp_configure(f->mgr, json_parse(f->arena, config, NULL)));
    CHECK(!lsp_configure(f->mgr, json_parse(f->arena, config, NULL))); // unchanged
    f->buf = buf_new(1, text);
    f->doc = lsp_doc_open(f->mgr, S("c"), "/tmp/a b.c", f->buf);
    CHECK(f->doc != NULL);
    return f;
}

static void teardown(Fixture *f) {
    lsp_doc_close(f->doc);
    lsp_doc_close(f->doc2);
    lsp_free(f->mgr);
    pool_free(f->pool);
    buf_free(f->buf);
    buf_free(f->buf2);
    if (f->kept) arena_free(f->kept);
    arena_free(f->arena);
    free(f);
}

#define WAIT_FOR(f, cond)                                                                          \
    do {                                                                                           \
        for (int i_ = 0; i_ < 5000 && !(cond); i_++) {                                             \
            lsp_poll((f)->mgr);                                                                    \
            os_sleep_ms(1);                                                                        \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

// Sends a request with `call` and waits for its reply.
#define ASK(f, call)                                                                               \
    do {                                                                                           \
        u32 before_ = (f)->replies;                                                                \
        CHECK((call) != 0);                                                                        \
        WAIT_FOR(f, (f)->replies > before_);                                                       \
    } while (0)

#define NO_EXTRA ((LspExtra){0})

static Str server_text(Fixture *f) {
    ASK(f, lsp_request_doc(f->doc, "fake/text", NO_EXTRA, on_reply, f, 0));
    return json_str(json_get(f->reply.result, "text"), S("?"));
}

static void check_sync(const char *flag) {
    Fixture *f = setup(flag, S("int main() {\n  // 日本🙂\n}\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    CHECK(lsp_doc_utf8(f->doc) == (strcmp(flag, "--utf16") != 0));
    Rng rng = rng_seed(5);
    static const char *words[] = {"x", "", "日", "🙂🙂", "\n", "two words", "é\n\n"};
    for (int round = 0; round < 60; round++) {
        for (u32 n = rng_below(&rng, 12); n > 0; n--) {
            u32 len = buf_len(f->buf), start = rng_below(&rng, len + 1);
            buf_edit(f->buf, start, MIN(len, start + rng_below(&rng, 9)),
                     str_from_cstr(words[rng_below(&rng, ARRAY_LEN(words))]));
            if (rng_below(&rng, 8) == 0) buf_undo(f->buf);
            if (rng_below(&rng, 8) == 0) lsp_poll(f->mgr);
        }
        CHECK_STR(server_text(f), rope_to_str(buf_text(f->buf), f->arena));
    }
    // More separate changes than are worth describing one by one, and a
    // message large enough to be parsed on the pool.
    char *big = arena_push(f->arena, 120001, 1);
    memset(big, 'a', 120000);
    for (int i = 99; i < 120000; i += 100) big[i] = '\n';
    buf_edit(f->buf, 0, buf_len(f->buf), (Str){big, 120000});
    CHECK_EQ(server_text(f).len, 120000);
    for (u32 i = 1200; i-- > 0;) buf_edit(f->buf, i * 100, i * 100, S("日"));
    CHECK_STR(server_text(f), rope_to_str(buf_text(f->buf), f->arena));
    teardown(f);
}

TEST(lsp_sync_utf8) {
    check_sync("--utf8");
}
TEST(lsp_sync_utf16) {
    check_sync("--utf16");
}
TEST(lsp_sync_full) {
    check_sync("--full");
}

TEST(lsp_diagnostics_follow_text) {
    Fixture *f = setup("--utf16", S("日 ok\n🙂 BAD\n"));
    u32 errors, warnings;
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 1));
    LspDiagnostic *d;
    u32 bad = (u32)str_find(rope_to_str(buf_text(f->buf), f->arena), S("BAD"));
    CHECK_EQ(lsp_diagnostics(f->doc, f->arena, &d), 1);
    CHECK_EQ(d[0].start, bad);
    CHECK_EQ(d[0].end, bad + 3);
    CHECK_STR(d[0].message, S("this is bad"));
    // Without another word from the server, it moves with its text.
    buf_edit(f->buf, 0, 0, S("new line 🙂\n"));
    CHECK_EQ(lsp_diagnostics(f->doc, f->arena, &d), 1);
    CHECK_EQ(d[0].start, bad + 14);
    LspProblem *p;
    CHECK_EQ(lsp_problems(f->mgr, f->arena, &p), 1);
    CHECK_EQ(p[0].pos.row, 2);
    CHECK_STR(p[0].path, S("/tmp/a b.c"));
    // Fixing the text clears it.
    buf_edit(f->buf, bad + 14, bad + 17, S("fine"));
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 0));
    teardown(f);
}

TEST(lsp_requests) {
    Fixture *f = setup("--utf16", S("日 alpha(BAD) MACRO\n🙂 alpha MACRO\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    CHECK(lsp_doc_can(f->doc, "hoverProvider"));
    CHECK(!lsp_doc_can(f->doc, "declarationProvider"));
    CHECK(lsp_doc_trigger(f->doc, "completionProvider", '.'));
    CHECK(!lsp_doc_trigger(f->doc, "completionProvider", 'x'));

    ASK(f, lsp_request_at(f->doc, "textDocument/hover", 5, NO_EXTRA, on_reply, f, 0));
    CHECK_STR(lsp_parse_markup(json_get(f->reply.result, "contents"), f->arena), S("word alpha"));

    LspLocation *loc;
    ASK(f, lsp_request_at(f->doc, "textDocument/references", 5, NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_locations(f->doc, f->reply.result, f->arena, &loc), 2);
    CHECK_STR(loc[1].path, S("/tmp/a b.c"));
    Str text = rope_to_str(buf_text(f->buf), f->arena);
    u32 second = lsp_pos_offset(buf_text(f->buf), loc[1].start);
    CHECK(str_starts_with(str_sub(text, second, text.len), S("alpha MACRO\n")));

    LspSymbol *sym;
    ASK(f, lsp_request_doc(f->doc, "textDocument/documentSymbol", NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_symbols(f->doc, f->reply.result, f->arena, &sym), 2);
    CHECK_STR(sym[1].name, S("inner"));
    CHECK_EQ(sym[1].depth, 1);

    LspSignature sig;
    ASK(f, lsp_request_at(f->doc, "textDocument/signatureHelp", 5, NO_EXTRA, on_reply, f, 0));
    CHECK(lsp_parse_signature(f->reply.result, f->arena, &sig));
    CHECK_STR(str_sub(sig.label, sig.param_start, sig.param_end), S("int b"));

    // Code actions carry the diagnostics they are about.
    u32 errors, warnings;
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 1));
    u32 bad = (u32)str_find(text, S("BAD"));
    ASK(f, lsp_request_code_actions(f->doc, bad, bad, on_reply, f, 0));
    CHECK_STR(json_str(json_get(json_at(f->reply.result, 0), "title"), S("")), S("Fix 1"));
    LspWorkspaceEdit we;
    CHECK(lsp_parse_workspace_edit(json_get(json_at(f->reply.result, 0), "edit"), false, f->arena,
                                   &we));
    CHECK_EQ(we.count, 1);
    // A command's effect comes back as an edit request from the server.
    JsonValue *command = json_at(f->reply.result, 1);
    Arena *keep = f->kept;
    f->kept = NULL;
    ASK(f, lsp_request_value(f->doc, "workspace/executeCommand", command, on_reply, f, 0));
    arena_free(keep);
    CHECK(str_starts_with(rope_to_str(buf_text(f->buf), f->arena), S("LOUD ")));

    // A reply knows whether the text moved on since the question.
    CHECK(f->reply.error.len == 0);
    u32 before = f->replies;
    lsp_request_doc(f->doc, "textDocument/formatting", NO_EXTRA, on_reply, f, 0);
    buf_edit(f->buf, 0, 0, S("x"));
    WAIT_FOR(f, f->replies > before);
    CHECK(!f->reply.doc_unchanged && !f->reply.all_unchanged);
    ASK(f, lsp_request_doc(f->doc, "textDocument/formatting", NO_EXTRA, on_reply, f, 0));
    CHECK(f->reply.doc_unchanged && f->reply.all_unchanged);

    // A cancelled request never answers.
    before = f->replies;
    lsp_cancel(f->doc, lsp_request_at(f->doc, "textDocument/hover", 5, NO_EXTRA, on_reply, f, 0));
    server_text(f);
    CHECK_EQ(f->replies, before + 1);
    teardown(f);
}

typedef struct TokenResult {
    u32 count, start;
    u8 style;
    bool done;
} TokenResult;

static void on_tokens(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    TokenResult *r = user;
    ArenaMark scratch = scratch_begin(NULL);
    LspToken *tok;
    r->count = lsp_parse_tokens(reply, scratch.arena, &tok);
    if (r->count > 1) r->start = tok[1].start, r->style = tok[1].style;
    r->done = true;
    scratch_end(scratch);
}

// A server's colors go over the grammar's, except where the grammar found a keyword: a
// Racket macro the file defines is a keyword, which racket-langserver calls a variable.
TEST(lsp_tokens_leave_keywords) {
    // "(swap! x y)": the grammar says keyword, function arguments; the server says variable.
    u8 styles[11] = {SYN_punctuation, SYN_keyword, SYN_keyword,    SYN_keyword,
                     SYN_keyword,     SYN_keyword, SYN_none,       SYN_none,
                     SYN_none,        SYN_none,    SYN_punctuation};
    LspToken tokens[] = {{1, 6, SYN_variable}, {7, 8, SYN_variable}, {9, 10, SYN_function}};
    lsp_paint_tokens(tokens, ARRAY_LEN(tokens), 0, 11, styles);
    for (u32 i = 1; i < 6; i++) CHECK_EQ(styles[i], SYN_keyword);
    CHECK_EQ(styles[7], SYN_variable);
    CHECK_EQ(styles[8], SYN_none);
    CHECK_EQ(styles[9], SYN_function);
    CHECK_EQ(styles[10], SYN_punctuation);
    // A window that starts inside a token, and one that ends inside another.
    u8 part[3] = {SYN_none, SYN_keyword, SYN_none};
    lsp_paint_tokens(tokens, ARRAY_LEN(tokens), 7, 10, part); // "x y"
    CHECK_EQ(part[0], SYN_variable);
    CHECK_EQ(part[1], SYN_keyword);
    CHECK_EQ(part[2], SYN_function);
    u8 one[2] = {SYN_none, SYN_none};
    lsp_paint_tokens(tokens, ARRAY_LEN(tokens), 8, 10, one);
    CHECK_EQ(one[0], SYN_none);
    CHECK_EQ(one[1], SYN_function);
    lsp_paint_tokens(NULL, 0, 0, 2, one); // no tokens: nothing changes
    CHECK_EQ(one[1], SYN_function);
}

TEST(lsp_semantic_tokens) {
    Fixture *f = setup("--utf16", S("日 MACRO\n\n🙂é MACRO\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    TokenResult r = {0};
    lsp_request_doc(f->doc, "textDocument/semanticTokens/full", NO_EXTRA, on_tokens, &r, 0);
    WAIT_FOR(f, r.done);
    CHECK_EQ(r.count, 2);
    CHECK_EQ(r.start, 18);
    CHECK_EQ(r.style, SYN_constant);
    teardown(f);
}

TEST(lsp_rename_across_documents) {
    Fixture *f = setup("--utf8", S("int alpha = 1;\nalpha++;\n"));
    f->buf2 = buf_new(1, S("extern int alpha;\n"));
    f->doc2 = lsp_doc_open(f->mgr, S("c"), "/tmp/b.c", f->buf2);
    WAIT_FOR(f, lsp_doc_ready(f->doc) && lsp_doc_ready(f->doc2));
    ASK(f, lsp_request_at(f->doc, "textDocument/rename", 5, (LspExtra){"newName", S("\"beta\"")},
                          on_reply, f, 0));
    LspWorkspaceEdit we;
    CHECK(lsp_parse_workspace_edit(f->reply.result, true, f->arena, &we));
    CHECK_EQ(we.count, 2);
    Buffer *bufs[] = {f->buf, f->buf2};
    for (u32 i = 0; i < we.count && i < 2; i++) {
        Replacement *r;
        CHECK(lsp_resolve_edits(buf_text(bufs[i]), we.files[i].edits, we.files[i].count, f->arena,
                                &r));
        Editor *ed = editor_new(bufs[i]);
        editor_apply(ed, r, we.files[i].count);
        editor_free(ed);
    }
    CHECK_STR(rope_to_str(buf_text(f->buf), f->arena), S("int beta = 1;\nbeta++;\n"));
    CHECK_STR(rope_to_str(buf_text(f->buf2), f->arena), S("extern int beta;\n"));
    // One undo step per buffer, recognisable on both stacks.
    u64 id = buf_undo_id(f->buf);
    CHECK(id != 0 && buf_redo_id(f->buf) == 0);
    buf_undo(f->buf);
    CHECK_EQ(buf_redo_id(f->buf), id);
    CHECK_EQ(buf_undo_id(f->buf), 0);
    CHECK_STR(rope_to_str(buf_text(f->buf), f->arena), S("int alpha = 1;\nalpha++;\n"));
    teardown(f);
}

TEST(lsp_restarts_after_crash) {
    Fixture *f = setup("--utf8", S("one BAD\n"));
    u32 errors, warnings;
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 1));
    ASK(f, lsp_request_doc(f->doc, "fake/crash", NO_EXTRA, on_reply, f, 0));
    CHECK(f->reply.error.len > 0); // pending requests are answered with an error
    CHECK(!lsp_doc_ready(f->doc));
    lsp_diagnostic_counts(f->doc, &errors, &warnings);
    CHECK_EQ(errors, 0);
    buf_edit(f->buf, 0, 0, S("while it was away 日\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    CHECK_STR(server_text(f), rope_to_str(buf_text(f->buf), f->arena));
    CHECK(f->messages >= 1);
    lsp_restart(f->mgr);
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    CHECK_STR(server_text(f), rope_to_str(buf_text(f->buf), f->arena));
    teardown(f);
}

TEST(lsp_unknown_server) {
    Arena *a = arena_new(0);
    LspManager *mgr = lsp_new((LspHost){0}, "/tmp", NULL, NULL);
    lsp_configure(mgr, json_parse(a,
                                  S("{\"c\":{\"command\":[\"no-such-server\"]},"
                                    "\"rust\":{\"enabled\":false},"
                                    "\"zig\":{\"command\":[\"/bin/cat\"]}}"),
                                  NULL));
    Buffer *buf = buf_new(1, S(""));
    CHECK(lsp_doc_open(mgr, S("c"), "/tmp/x.c", buf) == NULL);
    CHECK(lsp_doc_open(mgr, S("rust"), "/tmp/x.rs", buf) == NULL);
    CHECK(lsp_doc_open(mgr, S("cobol"), "/tmp/x.cob", buf) == NULL);
    // Something that is no language server at all: it only echoes.
    LspDoc *doc = lsp_doc_open(mgr, S("zig"), "/tmp/x.zig", buf);
    CHECK(doc != NULL);
    for (int i = 0; i < 50; i++) lsp_poll(mgr), os_sleep_ms(1);
    CHECK(!lsp_doc_ready(doc));
    lsp_doc_close(doc);
    lsp_free(mgr);
    buf_free(buf);
    arena_free(a);
}

TEST(lsp_uris) {
    Arena *a = arena_new(0);
    CHECK_STR(lsp_path_to_uri(a, S("/tmp/a b/é+.c")), S("file:///tmp/a%20b/%C3%A9%2B.c"));
    CHECK_STR(lsp_uri_to_path(a, S("file:///tmp/a%20b/%c3%a9%2B.c")), S("/tmp/a b/é+.c"));
    CHECK_STR(lsp_uri_to_path(a, S("file://localhost/x%")), S("/x%"));
    CHECK_EQ(lsp_uri_to_path(a, S("untitled:x")).len, 0);
    CHECK_EQ(lsp_uri_to_path(a, S("file:///a%00b")).len, 0);
    arena_free(a);
}

TEST(lsp_edits_are_sorted_and_checked) {
    Arena *a = arena_new(0);
    Rope text = rope_from_str(S("abc\ndef\n"));
    LspTextEdit edits[] = {{{1, 0, true}, {1, 3, true}, S("X")},
                           {{0, 1, true}, {0, 1, true}, S("1")},
                           {{0, 1, true}, {0, 1, true}, S("2")},
                           {{0, 1, true}, {0, 2, true}, S("3")}};
    Replacement *r;
    CHECK(lsp_resolve_edits(&text, edits, 4, a, &r));
    CHECK_STR(r[0].text, S("1"));
    CHECK_STR(r[1].text, S("2"));
    CHECK_STR(r[2].text, S("3"));
    CHECK_EQ(r[3].start, 4);
    edits[0] = (LspTextEdit){{0, 0, true}, {0, 3, true}, S("overlap")};
    CHECK(!lsp_resolve_edits(&text, edits, 4, a, &r));
    rope_free(&text);
    arena_free(a);
}

TEST(snippets) {
    Arena *a = arena_new(0);
    Snippet s = snippet_parse(a, S("for (${1:i} = 0; $1 < ${2:n}; $1++) {\n\t$0\n}"), S("  "),
                              S("    "), NULL);
    CHECK_STR(s.text, S("for (i = 0; i < n; i++) {\n      \n  }"));
    CHECK_EQ(s.count, 5);
    CHECK_EQ(s.stops[2].number, 1);
    CHECK_EQ(s.stops[3].number, 2);
    CHECK_EQ(s.stops[4].number, 0);
    s = snippet_parse(a, S("\\$x $ ${ a\\\\ ${1|one,two|} ${VAR:def} $VAR ${3:a${4:b}}"), S(""),
                      S("\t"), NULL);
    CHECK_STR(s.text, S("$x $ ${ a\\ one def  ab"));
    CHECK_EQ(s.count, 4);
    arena_free(a);
}

TEST(editor_completion) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("  comXX\n  com\n"));
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 5);
    Snippet s = editor_expand_snippet(ed, a, S("call(${1:int a}, ${2:b}) {\n\t$0\n}"), NULL);
    editor_complete(ed, 3, 2, &s);
    CHECK_STR(rope_to_str(buf_text(b), a), S("  call(int a, b) {\n      \n  }\n  com\n"));
    // The first placeholder is selected; typing replaces it, Tab goes on.
    editor_type(ed, S("1"));
    editor_type(ed, S("2"));
    CHECK(editor_snippet_next(ed, false));
    CHECK(editor_snippet_next(ed, true));
    CHECK_EQ(editor_primary(ed).end - editor_primary(ed).start, 2); // "12"
    CHECK(editor_snippet_next(ed, false));
    editor_type(ed, S("y"));
    CHECK(editor_snippet_next(ed, false));
    editor_type(ed, S("z"));
    CHECK(!editor_snippet_next(ed, false));
    CHECK_STR(rope_to_str(buf_text(b), a), S("  call(12, y) {\n      z\n  }\n  com\n"));
    // The whole completion is one undo step.
    for (int i = 0; i < 4; i++) editor_undo(ed);
    CHECK_STR(rope_to_str(buf_text(b), a), S("  comXX\n  com\n"));
    // Several cursors: the same word is completed at each.
    editor_set_cursor(ed, 13);
    editor_add_selection(ed, 5, 5);
    s = editor_expand_snippet(ed, a, S("done($1)"), NULL);
    editor_complete(ed, 3, 0, &s);
    CHECK_STR(rope_to_str(buf_text(b), a), S("  done()XX\n  done()\n"));
    // Its tab stop is in both copies.
    editor_type(ed, S("v"));
    CHECK_STR(rope_to_str(buf_text(b), a), S("  done(v)XX\n  done(v)\n"));
    CHECK(editor_snippet_next(ed, false));
    CHECK(!editor_snippet_next(ed, false));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(lsp_pulled_diagnostics) {
    Fixture *f = setup("--pull", S("ok\nBAD\n"));
    u32 errors, warnings;
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 1));
    buf_edit(f->buf, 0, 0, S("BAD "));
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 2));
    buf_edit(f->buf, 0, buf_len(f->buf), S("fine"));
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 0));
    teardown(f);
}

// A server that runs the project's code waits; one that does not starts.
TEST(lsp_waits_for_trust) {
    Arena *a = arena_new(0);
    LspManager *mgr = lsp_new((LspHost){0}, "/tmp", NULL, NULL);
    lsp_set_trusted(mgr, false);
    lsp_configure(mgr, json_parse(a,
                                  str_fmt(a,
                                          "{\"c\":{\"command\":[\"%s\"]},"
                                          "\"elixir\":{\"command\":[\"%s\",\"--utf16\"]}}",
                                          WYE_FAKE_LSP, WYE_FAKE_LSP),
                                  NULL));
    Buffer *c = buf_new(1, S("")), *ex = buf_new(1, S(""));
    LspDoc *dc = lsp_doc_open(mgr, S("c"), "/tmp/t.c", c);
    for (int i = 0; i < 5000 && !lsp_doc_ready(dc); i++) lsp_poll(mgr), os_sleep_ms(1);
    CHECK(lsp_doc_ready(dc));
    CHECK(lsp_wants_trust(mgr) == NULL);
    LspDoc *de = lsp_doc_open(mgr, S("elixir"), "/tmp/t.ex", ex);
    for (int i = 0; i < 50; i++) lsp_poll(mgr), os_sleep_ms(1);
    CHECK(!lsp_doc_ready(de));
    CHECK(lsp_wants_trust(mgr) != NULL);
    CHECK_STR(lsp_doc_status(de, a), S("fake_lsp: waiting for trust"));
    lsp_set_trusted(mgr, true);
    for (int i = 0; i < 5000 && !lsp_doc_ready(de); i++) lsp_poll(mgr), os_sleep_ms(1);
    CHECK(lsp_doc_ready(de));
    lsp_doc_close(dc);
    lsp_doc_close(de);
    lsp_free(mgr);
    buf_free(c);
    buf_free(ex);
    arena_free(a);
}

static Str sha(Arena *a, Str s, usize step) {
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    for (usize i = 0; i < s.len; i += step) sha256_update(&h, s.ptr + i, MIN(step, s.len - i));
    sha256_finish(&h, hex);
    return str_dup(a, str_from_cstr(hex));
}

TEST(sha256_vectors) {
    Arena *a = arena_new(0);
    CHECK_STR(sha(a, S(""), 1),
              S("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK_STR(sha(a, S("abc"), 1),
              S("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_STR(sha(a, S("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), 7),
              S("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    char *million = arena_push(a, 1000000, 1);
    memset(million, 'a', 1000000);
    CHECK_STR(sha(a, (Str){million, 1000000}, 977),
              S("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    arena_free(a);
}

TEST(install_npm_name_keeps_a_scope) {
    CHECK_STR(install_npm_name(S("pyright")), S("pyright"));
    CHECK_STR(install_npm_name(S("typescript@>=7")), S("typescript"));
    CHECK_STR(install_npm_name(S("@elm-tooling/elm-language-server")),
              S("@elm-tooling/elm-language-server"));
    CHECK_STR(install_npm_name(S("@scope/name@1.2")), S("@scope/name"));
    CHECK_STR(install_npm_name(S("@")), S("@"));
    CHECK_STR(install_npm_name(S("")), S(""));
}

TEST(install_picks_a_settled_release) {
    Arena *a = arena_new(0);
#define D "\"digest\":\"sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\""
#define U "\"browser_download_url\":\"https://x/y\""
    Str json =
        S("[{\"tag_name\":\"v5\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-12-07T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v4\",\"draft\":false,\"prerelease\":true,\"published_at\":"
          "\"2026-12-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v3\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-11-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," U "}]},"
          "{\"tag_name\":\"../v2\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-10-02T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v1\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-10-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac-28.zip\"," D "," U
          "},{\"name\":\"s-mac-27.zip\"," D "," U "},{\"name\":\"s-linux.zip\"," D "," U "}]}]");
    // Too recent, a preview, without a digest, and with a name that climbs out
    // of its folder: the last one is left.
    ReleaseAsset r;
    const JsonValue *v = json_parse(a, json, NULL);
    CHECK(v && install_pick_release(v, S("2026-12-05T00:00:00Z"), a, "s-mac", ".zip", &r));
    CHECK_STR(r.version, S("v1"));
    CHECK_STR(r.name, S("s-mac-28.zip"));
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "s-mac", ".zip", &r));
    CHECK_STR(r.version, S("v5"));
    CHECK(!install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "s-windows", ".zip", &r));
    CHECK(!install_pick_release(NULL, S("2026-12-08T00:00:00Z"), a, "s", ".zip", &r));
    // Programs published as they are, one per system and architecture.
    json = S("[{\"tag_name\":\"v0.2.4\",\"draft\":false,\"prerelease\":false,\"published_at\":"
             "\"2026-11-17T00:00:00Z\",\"assets\":[{\"name\":\"expert_checksums.txt\"," D "," U
             "},{\"name\":\"expert_darwin_amd64\"," D "," U "},{\"name\":\"expert_darwin_arm64\"," D
             "," U "},{\"name\":\"expert_linux_arm64\"," D "," U "}]}]");
    v = json_parse(a, json, NULL);
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "expert_darwin_arm64", "", &r));
    CHECK_STR(r.name, S("expert_darwin_arm64"));
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "expert_darwin_amd64", "", &r));
    CHECK_STR(r.name, S("expert_darwin_amd64"));
    CHECK(!install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "expert_linux_amd64", "", &r));
#undef D
#undef U
    arena_free(a);
}

// Hovers say whether they are Markdown; code given with its language becomes a block.
TEST(lsp_markup_kinds) {
    Arena *a = arena_new(0);
    bool md = false;
    JsonValue *v =
        json_parse(a, S("{\"kind\":\"markdown\",\"value\":\"```c\\nint x;\\n```\\n**b**\"}"), NULL);
    CHECK_STR(lsp_parse_markup_rich(v, a, &md), S("```c\nint x;\n```\n**b**"));
    CHECK(md);
    CHECK_STR(lsp_parse_markup(v, a), S("int x;\n**b**"));
    v = json_parse(a, S("{\"kind\":\"plaintext\",\"value\":\"a * b * c\"}"), NULL);
    CHECK_STR(lsp_parse_markup_rich(v, a, &md), S("a * b * c"));
    CHECK(!md);
    v = json_parse(a, S("[{\"language\":\"c\",\"value\":\"int x;\"},\"text\"]"), NULL);
    CHECK_STR(lsp_parse_markup_rich(v, a, &md), S("```c\nint x;\n```\n\ntext"));
    CHECK(md);
    CHECK_STR(lsp_parse_markup_rich(NULL, a, &md), S(""));
    CHECK(!md);
    arena_free(a);
}

// Colors written in the text, the ranges that are edited as one, and text offered at the
// cursor.
TEST(lsp_colors_linked_ranges_and_inline_completions) {
    Fixture *f = setup("--utf16", S("é = \"#ff8000\"; b = \"#0000ff\";\n<twin></twin>\ninl:\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    CHECK(lsp_doc_can(f->doc, "colorProvider"));
    CHECK(lsp_doc_can(f->doc, "linkedEditingRangeProvider"));
    CHECK(lsp_doc_can(f->doc, "inlineCompletionProvider"));
    Str text = rope_to_str(buf_text(f->buf), f->arena);

    LspColor *colors;
    ASK(f, lsp_request_doc(f->doc, "textDocument/documentColor", NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_colors(&f->reply, f->arena, &colors), 2);
    CHECK_STR(str_sub(text, colors[0].start, colors[0].end), S("#ff8000"));
    CHECK(colors[0].red == 1 && colors[0].blue == 0 && colors[0].alpha == 1);
    CHECK(colors[0].green > 0.5f && colors[0].green < 0.51f);
    CHECK_STR(str_sub(text, colors[1].start, colors[1].end), S("#0000ff"));
    CHECK(colors[1].blue == 1 && colors[1].red == 0);

    LspRange *r;
    u32 twin = (u32)str_find(text, S("twin")) + 2;
    ASK(f,
        lsp_request_at(f->doc, "textDocument/linkedEditingRange", twin, NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_linked_ranges(&f->reply, f->arena, &r), 2);
    CHECK_EQ(r[0].start, twin - 2);
    CHECK_STR(str_sub(text, r[1].start, r[1].end), S("twin"));
    CHECK(r[1].start > r[0].end);
    // A place that is linked to nothing.
    ASK(f, lsp_request_at(f->doc, "textDocument/linkedEditingRange", 0, NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_linked_ranges(&f->reply, f->arena, &r), 0);

    LspInlineCompletion *items;
    u32 end = (u32)str_find(text, S("inl:")) + 4;
    LspExtra automatic = {"context", S("{\"triggerKind\":2}")};
    ASK(f, lsp_request_at(f->doc, "textDocument/inlineCompletion", end, automatic, on_reply, f, 0));
    CHECK_EQ(lsp_parse_inline_completions(&f->reply, f->arena, &items), 1);
    CHECK_STR(items[0].text, S("inl: by the server"));
    CHECK(items[0].has_range);
    CHECK_EQ(items[0].start, end - 4);
    CHECK_EQ(items[0].end, end);
    ASK(f, lsp_request_at(f->doc, "textDocument/inlineCompletion", 0, automatic, on_reply, f, 0));
    CHECK_EQ(lsp_parse_inline_completions(&f->reply, f->arena, &items), 0);
    teardown(f);
}

// What a server may answer about colors, linked ranges and inline completions, well formed or
// not.
TEST(lsp_parse_colors_linked_ranges_and_inline_completions_of_any_shape) {
    Fixture *f = setup("--utf8", S("abcdef\nabcdef\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    ASK(f, lsp_request_doc(f->doc, "textDocument/documentColor", NO_EXTRA, on_reply, f, 0));
    LspReply reply = f->reply;
#define RANGE(l, a, b)                                                                             \
    "{\"start\":{\"line\":" #l ",\"character\":" #a "},\"end\":{\"line\":" #l ",\"character\":" #b \
    "}}"
    // Channels out of range are brought back; a color without a range, an empty one and one
    // inside another are left out; the rest comes in the order of the text.
    reply.result = json_parse(
        f->arena,
        S("[{\"range\":" RANGE(
            1, 0, 3) ",\"color\":{\"red\":7,\"green\":-1,\"blue\":0.25}},"
                     "{\"color\":{\"red\":1}},{\"range\":" RANGE(
                         0, 2, 2) ",\"color\":{}},"
                                  "{\"range\":" RANGE(
                                      0, 1, 4) ",\"color\":{\"alpha\":\"x\"}},"
                                               "{\"range\":" RANGE(
                                                   0, 2,
                                                   3) ",\"color\":{}},{\"range\":" RANGE(0, 4,
                                                                                         6) "},7]"),
        NULL);
    LspColor *colors;
    CHECK_EQ(lsp_parse_colors(&reply, f->arena, &colors), 2);
    CHECK_EQ(colors[0].start, 1);
    CHECK_EQ(colors[0].end, 4);
    CHECK(colors[0].alpha == 0);
    CHECK_EQ(colors[1].start, 7);
    CHECK(colors[1].red == 1 && colors[1].green == 0 && colors[1].blue == 0.25f);
    reply.result = json_parse(f->arena, S("{\"range\":1}"), NULL);
    CHECK_EQ(lsp_parse_colors(&reply, f->arena, &colors), 0);
    // A color that starts where another ends is kept; an empty one is not, wherever it is.
    reply.result =
        json_parse(f->arena,
                   S("[{\"range\":" RANGE(1, 3, 5) ",\"color\":{}},{\"range\":" RANGE(
                       1, 0, 3) ",\"color\":{}},{\"range\":" RANGE(1, 6, 6) ",\"color\":{}}]"),
                   NULL);
    CHECK_EQ(lsp_parse_colors(&reply, f->arena, &colors), 2);
    CHECK_EQ(colors[0].end, 10);
    CHECK_EQ(colors[1].start, 10);

    LspRange *r;
    reply.result = json_parse(
        f->arena, S("{\"ranges\":[" RANGE(1, 1, 3) "," RANGE(0, 1, 3) "," RANGE(0, 4, 6) "]}"),
        NULL);
    CHECK_EQ(lsp_parse_linked_ranges(&reply, f->arena, &r), 3);
    CHECK_EQ(r[0].start, 1);
    CHECK_EQ(r[1].start, 4);
    CHECK_EQ(r[2].start, 8);
    CHECK_EQ(r[2].end, 10);
    // One range, ranges of different lengths, ranges that overlap, the same range twice, and
    // a range that is none: nothing is linked.
    const char *const none[] = {"{\"ranges\":[" RANGE(0, 1, 3) "]}",
                                "{\"ranges\":[" RANGE(0, 1, 3) "," RANGE(1, 1, 4) "]}",
                                "{\"ranges\":[" RANGE(0, 1, 3) "," RANGE(0, 2, 4) "]}",
                                "{\"ranges\":[" RANGE(0, 1, 3) "," RANGE(0, 1, 3) "]}",
                                "{\"ranges\":[" RANGE(0, 1, 3) ",4]}",
                                "{\"ranges\":[4," RANGE(0, 1, 1) "," RANGE(1, 2, 2) "]}",
                                "{\"ranges\":7}",
                                "[" RANGE(0, 1, 3) "," RANGE(1, 1, 3) "]",
                                "null"};
    for (usize i = 0; i < ARRAY_LEN(none); i++) {
        reply.result = json_parse(f->arena, str_from_cstr(none[i]), NULL);
        CHECK_EQ(lsp_parse_linked_ranges(&reply, f->arena, &r), 0);
    }
    // Empty ranges at different places are linked: a name still to be typed.
    reply.result =
        json_parse(f->arena, S("{\"ranges\":[" RANGE(0, 1, 1) "," RANGE(1, 2, 2) "]}"), NULL);
    CHECK_EQ(lsp_parse_linked_ranges(&reply, f->arena, &r), 2);
    // So are two that touch.
    reply.result =
        json_parse(f->arena, S("{\"ranges\":[" RANGE(0, 1, 3) "," RANGE(0, 3, 5) "]}"), NULL);
    CHECK_EQ(lsp_parse_linked_ranges(&reply, f->arena, &r), 2);

    // A list or an object with one; text as a string or as a snippet; an item without text
    // or with a range that is none is left out.
    LspInlineCompletion *items;
    reply.result = json_parse(
        f->arena,
        S("[{\"insertText\":\"one\"},{\"insertText\":{\"kind\":\"snippet\",\"value\":\"two\"},"
          "\"range\":" RANGE(1, 2, 4) "},{\"insertText\":\"\"},{\"filterText\":\"x\"},"
                                      "{\"insertText\":\"bad\",\"range\":3},5]"),
        NULL);
    CHECK_EQ(lsp_parse_inline_completions(&reply, f->arena, &items), 2);
    CHECK_STR(items[0].text, S("one"));
    CHECK(!items[0].has_range);
    CHECK_STR(items[1].text, S("two"));
    CHECK(items[1].has_range);
    CHECK_EQ(items[1].start, 9);
    CHECK_EQ(items[1].end, 11);
    reply.result = json_parse(f->arena, S("{\"items\":[{\"insertText\":\"three\"}]}"), NULL);
    CHECK_EQ(lsp_parse_inline_completions(&reply, f->arena, &items), 1);
    CHECK_STR(items[0].text, S("three"));
    // An empty range is one: the text goes in there.
    reply.result =
        json_parse(f->arena, S("[{\"insertText\":\"four\",\"range\":" RANGE(0, 2, 2) "}]"), NULL);
    CHECK_EQ(lsp_parse_inline_completions(&reply, f->arena, &items), 1);
    CHECK(items[0].has_range);
    CHECK_EQ(items[0].start, 2);
    CHECK_EQ(items[0].end, 2);
    reply.result = json_parse(f->arena, S("{\"items\":3}"), NULL);
    CHECK_EQ(lsp_parse_inline_completions(&reply, f->arena, &items), 0);
#undef RANGE
    teardown(f);
}

// The requests beyond the first ones: highlights, lenses, links, folds, selection ranges,
// prepared renames, hierarchies, and formatting a range or as one types.
TEST(lsp_more_requests) {
    Fixture *f =
        setup("--utf16", S("int helper(int a);   \nint main(void) {\n  return helper(1);  \n"
                           "}\n// LINK Base Derived\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    Str text = rope_to_str(buf_text(f->buf), f->arena);
    u32 helper = (u32)str_find(text, S("helper")) + 2;

    LspRange *r;
    ASK(f,
        lsp_request_at(f->doc, "textDocument/documentHighlight", helper, NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_highlights(&f->reply, f->arena, &r), 2);
    CHECK_STR(str_sub(text, r[1].start, r[1].end), S("helper"));
    CHECK_EQ(r[0].kind, 2);

    LspLens *lens;
    ASK(f, lsp_request_doc(f->doc, "textDocument/codeLens", NO_EXTRA, on_reply, f, 0));
    u32 n = lsp_parse_lenses(&f->reply, f->arena, &lens);
    CHECK_EQ(n, 3);
    CHECK_EQ(lens[0].title.len, 0); // to be resolved
    CHECK_EQ(lens[1].offset, (u32)str_find(text, S("int a")));
    Arena *keep = f->kept;
    f->kept = NULL;
    ASK(f, lsp_request_value(f->doc, "codeLens/resolve", lens[0].raw, on_reply, f, 0));
    arena_free(keep);
    CHECK_STR(json_str(json_path(f->reply.result, "command.title"), S("")), S("1 reference"));

    LspLink *links;
    ASK(f, lsp_request_doc(f->doc, "textDocument/documentLink", NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_links(&f->reply, f->arena, &links), 1);
    CHECK_STR(links[0].target, S("file:///tmp/two.c"));
    CHECK_STR(str_sub(text, links[0].start, links[0].end), S("LINK"));

    LspFold *folds;
    ASK(f, lsp_request_doc(f->doc, "textDocument/foldingRange", NO_EXTRA, on_reply, f, 0));
    CHECK_EQ(lsp_parse_folds(f->reply.result, f->arena, &folds), 1);
    CHECK(folds[0].start_row == 1 && folds[0].end_row == 3);

    Arena *pa = f->arena;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_array(&w);
    json_begin_object(&w);
    json_key(&w, "line");
    json_write_int(&w, 2);
    json_key(&w, "character");
    json_write_int(&w, 11);
    json_end_object(&w);
    json_end_array(&w);
    Str positions = str_dup(pa, (Str){(const char *)b.items, b.len});
    array_free(&b);
    ASK(f, lsp_request_doc(f->doc, "textDocument/selectionRange",
                           (LspExtra){"positions", positions}, on_reply, f, 0));
    CHECK_EQ(lsp_parse_selection_ranges(&f->reply, f->arena, &r), 3);
    CHECK_STR(str_sub(text, r[0].start, r[0].end), S("helper"));
    CHECK_STR(str_sub(text, r[1].start, r[1].end), S("  return helper(1);  "));
    CHECK(r[2].start == 0 && r[2].end == text.len);

    LspPrepared prep;
    ASK(f, lsp_request_at(f->doc, "textDocument/prepareRename", helper, NO_EXTRA, on_reply, f, 0));
    CHECK(lsp_parse_prepare_rename(&f->reply, f->arena, &prep));
    CHECK_STR(prep.placeholder, S("helper"));
    CHECK_STR(str_sub(text, prep.start, prep.end), S("helper"));
    ASK(f, lsp_request_at(f->doc, "textDocument/prepareRename", 1, NO_EXTRA, on_reply, f, 0));
    CHECK(!lsp_parse_prepare_rename(&f->reply, f->arena, &prep)); // "int"

    LspHierarchyItem *items;
    ASK(f, lsp_request_at(f->doc, "textDocument/prepareCallHierarchy", helper, NO_EXTRA, on_reply,
                          f, 0));
    CHECK_EQ(lsp_parse_hierarchy(f->doc, f->reply.result, NULL, f->arena, &items), 1);
    CHECK_STR(items[0].name, S("helper"));
    keep = f->kept;
    f->kept = NULL;
    const JsonValue *item = items[0].raw;
    ByteBuf ib = {0};
    JsonWriter iw = json_writer(&ib);
    json_write_value(&iw, item);
    Str item_json = str_dup(pa, (Str){(const char *)ib.items, ib.len});
    array_free(&ib);
    arena_free(keep);
    JsonValue *params = json_parse(pa, str_fmt(pa, "{\"item\":%.*s}", STR_ARG(item_json)), NULL);
    ASK(f, lsp_request_value(f->doc, "callHierarchy/incomingCalls", params, on_reply, f, 0));
    CHECK_EQ(lsp_parse_hierarchy(f->doc, f->reply.result, "from", f->arena, &items), 1);
    CHECK_STR(items[0].name, S("main"));
    CHECK_EQ(items[0].start.row, 1);
    CHECK_STR(items[0].path, S("/tmp/a b.c"));
    ASK(f, lsp_request_value(f->doc, "typeHierarchy/supertypes", params, on_reply, f, 0));
    CHECK_EQ(lsp_parse_hierarchy(f->doc, f->reply.result, NULL, f->arena, &items), 1);
    CHECK_STR(items[0].name, S("Base"));

    // The trailing spaces of the first line only, then of the line typed on.
    u32 line2 = (u32)str_find(text, S("  return"));
    Str options = S("{\"tabSize\":4,\"insertSpaces\":true}");
    ASK(f,
        lsp_request_range(f->doc, "textDocument/rangeFormatting", 0, (u32)str_find(text, S("\n")),
                          (LspExtra){"options", options}, on_reply, f, 0));
    LspTextEdit *edits;
    CHECK(lsp_parse_text_edits(f->reply.result, false, f->arena, &edits, &n));
    CHECK_EQ(n, 1);
    CHECK_EQ(edits[0].start.row, 0);
    ASK(f, lsp_request_on_type(f->doc, line2 + 18, ';', options, on_reply, f, 0));
    CHECK(lsp_parse_text_edits(f->reply.result, false, f->arena, &edits, &n));
    CHECK_EQ(n, 1);
    CHECK_EQ(edits[0].start.row, 2);
    teardown(f);
}

static Str server_log(Fixture *f) {
    ASK(f, lsp_request_doc(f->doc, "fake/log", NO_EXTRA, on_reply, f, 0));
    return json_str(json_get(f->reply.result, "log"), S("?"));
}

// Servers hear about the files that change on disk when they asked to, and take part in
// renames.
TEST(lsp_files_of_the_project) {
    Fixture *f = setup("--utf8", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    server_text(f); // the registration has arrived by the time this is answered
    LspFileChange changes[] = {{S("/tmp/x/new.c"), LSP_FILE_CREATED},
                               {S("/tmp/notes.txt"), LSP_FILE_CHANGED},
                               {S("/tmp/.git/index.c"), LSP_FILE_CHANGED},
                               {S("/tmp/y.h"), LSP_FILE_CHANGED},
                               {S("/tmp/z.h"), LSP_FILE_DELETED}};
    lsp_files_changed(f->mgr, changes, ARRAY_LEN(changes));
    lsp_files_changed(f->mgr, changes + 1, 1); // nothing they watch: not sent at all
    Str log = server_log(f);
    CHECK_STR(log, S("didChangeWatchedFiles {\"changes\":[{\"uri\":\"file:///tmp/x/new.c\","
                     "\"type\":1},{\"uri\":\"file:///tmp/z.h\",\"type\":3}]}\n"));
    // A rename: the edits first, from every server that wants to see it, then the news.
    CHECK_EQ(
        lsp_will_rename_files(f->mgr, S("/tmp/notes.txt"), S("/tmp/n.txt"), false, on_reply, f, 0),
        0);
    ASK(f, lsp_will_rename_files(f->mgr, S("/tmp/a b.c"), S("/tmp/c.c"), false, on_reply, f, 0));
    LspWorkspaceEdit we;
    CHECK(lsp_parse_workspace_edit(f->reply.result, true, f->arena, &we));
    CHECK_EQ(we.count, 1);
    CHECK_STR(we.files[0].edits[0].text, S("// moved to file:///tmp/c.c\n"));
    lsp_did_rename_files(f->mgr, S("/tmp/a b.c"), S("/tmp/c.c"), false);
    log = server_log(f);
    CHECK(str_ends_with(log, S("didRenameFiles {\"files\":[{\"oldUri\":\"file:///tmp/a%20b.c\","
                               "\"newUri\":\"file:///tmp/c.c\"}]}\n")));
    teardown(f);
}

TEST(lsp_glob_patterns) {
    CHECK(lsp_glob_match(S("**/*.c"), S("/tmp/a/b.c")));
    CHECK(lsp_glob_match(S("**/*.c"), S("b.c")));
    CHECK(!lsp_glob_match(S("*.c"), S("a/b.c")));
    CHECK(lsp_glob_match(S("*.c"), S("b.c")));
    CHECK(lsp_glob_match(S("src/**"), S("src/a/b/c")));
    CHECK(lsp_glob_match(S("**/*.{ts,tsx}"), S("x/y.tsx")));
    CHECK(!lsp_glob_match(S("**/*.{ts,tsx}"), S("x/y.js")));
    CHECK(lsp_glob_match(S("file[0-9].?s"), S("file7.js")));
    CHECK(!lsp_glob_match(S("file[!0-9].js"), S("file7.js")));
    CHECK(!lsp_glob_match(S("a?c"), S("a/c")));
    CHECK(lsp_glob_match(S("**/Cargo.toml"), S("/w/crates/x/Cargo.toml")));
    CHECK(!lsp_glob_match(S("{a,b"), S("a")));
    // Patterns that would take long give up instead.
    CHECK(!lsp_glob_match(S("**/**/**/**/**/**/**/**/**/**/x"),
                          S("/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/a/y")));
}

static Fixture *setup_config(Str config, const char *path, Str text) {
    Fixture *f = calloc(1, sizeof *f);
    f->arena = arena_new(0);
    f->pool = pool_new(1);
    f->mgr = lsp_new((LspHost){.user = f, .message = on_message, .apply_edit = on_apply}, "/tmp",
                     NULL, f->pool);
    CHECK(lsp_configure(f->mgr, json_parse(f->arena, config, NULL)));
    f->buf = buf_new(1, text);
    f->doc = lsp_doc_open(f->mgr, S("c"), path, f->buf);
    CHECK(f->doc != NULL);
    return f;
}

typedef struct ActionReplies {
    u32 count;
    u64 tags[4];
    LspDoc *docs[4];
    char titles[4][32];
} ActionReplies;

static void on_actions(void *user, u64 tag, LspReply *reply) {
    ActionReplies *got = user;
    if (got->count == ARRAY_LEN(got->tags)) return;
    Str title = json_str(json_get(json_at(reply->result, 0), "title"), S(""));
    snprintf(got->titles[got->count], sizeof got->titles[0], "%.*s", STR_ARG(title));
    got->docs[got->count] = reply->doc;
    got->tags[got->count++] = tag;
}

static void on_hovers(void *user, u64 tag, LspReply *reply) {
    ActionReplies *got = user;
    if (got->count == ARRAY_LEN(got->tags)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = lsp_parse_markup(json_get(reply->result, "contents"), scratch.arena);
    snprintf(got->titles[got->count], sizeof got->titles[0], "%.*s", STR_ARG(text));
    scratch_end(scratch);
    got->docs[got->count] = reply->doc;
    got->tags[got->count++] = tag;
}

// Three servers for one file: the language's own offers only hover; one more is asked first
// for hover; the third answers what the others lack. Problems come from all three.
TEST(lsp_several_servers) {
    Arena *a = arena_new(0);
    Str config = str_fmt(a,
                         "{\"c\":{\"command\":[\"%s\",\"--utf8\",\"--bare\",\"--tag\",\"own \"],"
                         "\"additional_servers\":["
                         "{\"command\":[\"%s\",\"--utf8\",\"--tag\",\"ruff "
                         "\"],\"features\":[\"hover\",\"nonsense\"]},"
                         "{\"command\":[\"%s\",\"--utf16\",\"--tag\",\"third \"]},"
                         "{\"command\":[]},{\"enabled\":false,\"command\":[\"%s\"]}]}}",
                         WYE_FAKE_LSP, WYE_FAKE_LSP, WYE_FAKE_LSP, WYE_FAKE_LSP);
    Fixture *f = setup_config(config, "/tmp/several.c", S("日 alpha BAD\nalpha\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    u32 errors, warnings;
    WAIT_FOR(f, (lsp_diagnostic_counts(f->doc, &errors, &warnings), errors == 3));
    LspDiagnostic *d;
    CHECK_EQ(lsp_diagnostics(f->doc, f->arena, &d), 3);
    Str all = S("");
    for (u32 i = 0; i < 3; i++) all = str_fmt(a, "%.*s|%.*s", STR_ARG(all), STR_ARG(d[i].message));
    CHECK(str_find(all, S("own this")) != STR_NPOS && str_find(all, S("ruff this")) != STR_NPOS &&
          str_find(all, S("third this")) != STR_NPOS);
    // Every server's copy of the text follows the edits, in its own encoding.
    buf_edit(f->buf, 0, 0, S("🙂 "));
    WAIT_FOR(f, lsp_doc_can(f->doc, "referencesProvider"));
    // Hover: the server asked first for it, not the language's own.
    ASK(f, lsp_request_at(f->doc, "textDocument/hover", 9, NO_EXTRA, on_reply, f, 0));
    CHECK_STR(lsp_parse_markup(json_get(f->reply.result, "contents"), f->arena),
              S("ruff word alpha"));
    CHECK(f->reply.doc != f->doc && lsp_doc_primary(f->reply.doc) == f->doc);
    // References: neither of the first two offers them; the third does, in UTF-16.
    ASK(f, lsp_request_at(f->doc, "textDocument/references", 9, NO_EXTRA, on_reply, f, 0));
    LspDoc *third = f->reply.doc;
    CHECK(third != f->doc && !lsp_doc_utf8(third));
    LspLocation *loc;
    CHECK_EQ(lsp_parse_locations(third, f->reply.result, f->arena, &loc), 2);
    CHECK_EQ(lsp_pos_offset(buf_text(f->buf), loc[0].start), 9);
    ASK(f, lsp_request_doc(third, "fake/text", NO_EXTRA, on_reply, f, 0));
    CHECK_STR(json_str(json_get(f->reply.result, "text"), S("?")),
              rope_to_str(buf_text(f->buf), f->arena));
    CHECK(lsp_doc_can(f->doc, "codeLensProvider") && !lsp_doc_can(f->doc, "declarationProvider"));
    CHECK(lsp_doc_trigger(f->doc, "completionProvider", '.'));
    CHECK_STR(lsp_doc_status(f->doc, a), S("fake_lsp + fake_lsp + fake_lsp"));
    // Code actions come from every server that offers them, each reply tagged with its place
    // and each request with the problem its own server found there.
    ActionReplies got = {0};
    u32 bad = (u32)str_find(rope_to_str(buf_text(f->buf), a), S("BAD"));
    CHECK_EQ(lsp_request_code_actions(f->doc, bad, bad + 3, on_actions, &got, 0x500), 2);
    WAIT_FOR(f, got.count == 2);
    for (u32 i = 0; i < got.count; i++) {
        CHECK(got.tags[i] == 0x501 || got.tags[i] == 0x502);
        CHECK(got.docs[i] != f->doc && lsp_doc_primary(got.docs[i]) == f->doc);
        CHECK_STR(str_from_cstr(lsp_doc_server_name(got.docs[i])), S("fake_lsp"));
        CHECK_STR(str_from_cstr(got.titles[i]),
                  got.tags[i] == 0x501 ? S("ruff Fix 1") : S("third Fix 1"));
    }
    CHECK(got.docs[0] != got.docs[1]);
    // Hover from every server that offers it and is not kept to other features: the
    // language's own, the one that names hover and the one that names nothing.
    ActionReplies hovers = {0};
    u64 ids[4] = {0};
    CHECK_EQ(lsp_request_all_at(f->doc, "textDocument/hover", 9, NO_EXTRA, on_hovers, &hovers,
                                0x700, ids, 4),
             3);
    CHECK(ids[0] && ids[1] && ids[2] && ids[0] != ids[1] && ids[1] != ids[2]);
    WAIT_FOR(f, hovers.count == 3);
    bool seen[3] = {false, false, false};
    for (u32 i = 0; i < hovers.count; i++) {
        u64 k = hovers.tags[i] - 0x700;
        CHECK(k < 3);
        if (k >= 3) continue;
        seen[k] = true;
        static const char *const k_want[] = {"own word alpha", "ruff word alpha",
                                             "third word alpha"};
        CHECK_STR(str_from_cstr(hovers.titles[i]), str_from_cstr(k_want[k]));
        CHECK((hovers.docs[i] == f->doc) == (k == 0));
    }
    CHECK(seen[0] && seen[1] && seen[2]);
    // No more than the caller has room for, and none for what no server offers.
    hovers = (ActionReplies){0};
    CHECK_EQ(lsp_request_all_at(f->doc, "textDocument/hover", 9, NO_EXTRA, on_hovers, &hovers,
                                0x700, ids, 2),
             2);
    WAIT_FOR(f, hovers.count == 2);
    CHECK_EQ(lsp_request_all_at(f->doc, "textDocument/declaration", 9, NO_EXTRA, on_hovers, &hovers,
                                0x700, ids, 4),
             0);
    // References: only the third offers them.
    hovers = (ActionReplies){0};
    CHECK_EQ(lsp_request_all_at(f->doc, "textDocument/references", 9, NO_EXTRA, on_hovers, &hovers,
                                0x900, ids, 4),
             1);
    WAIT_FOR(f, hovers.count == 1);
    CHECK_EQ(hovers.tags[0], 0x900);
    CHECK(hovers.docs[0] == third);
    // An action goes back to the server that offered it, not to the one routing would pick.
    ASK(f, lsp_request_to(third, "fake/text", NULL, on_reply, f, 0));
    CHECK(f->reply.doc == third);
    // A request that went to another server is cancelled through the file's document.
    u32 before = f->replies;
    lsp_cancel(f->doc, lsp_request_at(f->doc, "textDocument/hover", 9, NO_EXTRA, on_reply, f, 0));
    server_text(f);
    CHECK_EQ(f->replies, before + 1);
    teardown(f);
    arena_free(a);
}

// Folders added to the project: a server that does not take workspace folders gets an
// instance of its own in the folder; one that does hears of the change and keeps the file.
TEST(lsp_added_folders) {
    Arena *a = arena_new(0);
    char dir[] = "/tmp/wye-folder-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    const char *folders[] = {dir};
    char *inside = str_cstr(a, str_fmt(a, "%s/b.c", dir));

    Fixture *f = setup_config(str_fmt(a, "{\"c\":{\"command\":[\"%s\",\"--utf8\"]}}", WYE_FAKE_LSP),
                              "/tmp/main.c", S("int a;\n"));
    lsp_set_folders(f->mgr, folders, 1);
    f->buf2 = buf_new(1, S("int b;\n"));
    f->doc2 = lsp_doc_open(f->mgr, S("c"), inside, f->buf2);
    CHECK(f->doc2 != NULL);
    WAIT_FOR(f, lsp_doc_ready(f->doc) && lsp_doc_ready(f->doc2));
    LspServerInfo *info;
    CHECK_EQ(lsp_servers(f->mgr, a, &info), 2);
    ASK(f, lsp_request_doc(f->doc2, "fake/root", NO_EXTRA, on_reply, f, 0));
    CHECK_STR(json_str(json_get(f->reply.result, "root"), S("")),
              lsp_path_to_uri(a, str_from_cstr(dir)));
    // rootPath too, deprecated but required by some servers (racket-langserver).
    CHECK_STR(json_str(json_get(f->reply.result, "path"), S("")), str_from_cstr(dir));
    ASK(f, lsp_request_doc(f->doc, "fake/root", NO_EXTRA, on_reply, f, 0));
    const JsonValue *listed = json_get(f->reply.result, "folders");
    CHECK(listed && listed->item_count == 2);
    teardown(f);

    f = setup_config(
        str_fmt(a, "{\"c\":{\"command\":[\"%s\",\"--utf8\",\"--folders\"]}}", WYE_FAKE_LSP),
        "/tmp/main.c", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    lsp_set_folders(f->mgr, folders, 1);
    lsp_set_folders(f->mgr, folders, 1); // nothing changed: nothing sent
    f->buf2 = buf_new(1, S("int b;\n"));
    f->doc2 = lsp_doc_open(f->mgr, S("c"), inside, f->buf2);
    WAIT_FOR(f, lsp_doc_ready(f->doc2));
    CHECK_EQ(lsp_servers(f->mgr, a, &info), 1);
    lsp_set_folders(f->mgr, NULL, 0);
    Str log = server_log(f);
    Str uri = lsp_path_to_uri(a, str_from_cstr(dir));
    CHECK_STR(log, str_fmt(a,
                           "didChangeWorkspaceFolders {\"event\":{\"added\":[{\"uri\":\"%.*s\","
                           "\"name\":\"%s\"}],\"removed\":[]}}\n"
                           "didChangeWorkspaceFolders {\"event\":{\"added\":[],\"removed\":[{"
                           "\"uri\":\"%.*s\",\"name\":\"%s\"}]}}\n",
                           STR_ARG(uri), dir, STR_ARG(uri), dir));
    teardown(f);
    rmdir(dir);
    arena_free(a);
}

TEST(lsp_language_id_names_in_the_protocol) {
    CHECK(!strcmp(lsp_language_id("rust", "/p/main.rs"), "rust"));
    CHECK(!strcmp(lsp_language_id("bash", "/p/run.sh"), "shellscript"));
    CHECK(!strcmp(lsp_language_id("objc", "/p/App.m"), "objective-c"));
    CHECK(!strcmp(lsp_language_id("tsx", "/p/App.tsx"), "typescriptreact"));
    CHECK(!strcmp(lsp_language_id("arduino", "/p/Blink.ino"), "cpp"));
    CHECK(!strcmp(lsp_language_id("fsharp_signature", "/p/Lib.fsi"), "fsharp"));
    CHECK(!strcmp(lsp_language_id("terraform", "/p/main.tf"), "terraform"));
    CHECK(!strcmp(lsp_language_id("terraform", "/p/prod.tfvars"), "terraform-vars"));
    CHECK(!strcmp(lsp_language_id("terraform", "/p/tfvars"), "terraform"));
}

// What the server gets when it asks for a section of its configuration.
static Str configured(Fixture *f, const char *section) {
    Str extra = str_fmt(f->arena, "\"%s\"", section);
    ASK(f, lsp_request_doc(f->doc, "fake/configuration", (LspExtra){"section", extra}, on_reply, f,
                           0));
    for (int i = 0; i < 2000; i++) {
        ASK(f, lsp_request_doc(f->doc, "fake/configured", NO_EXTRA, on_reply, f, 0));
        const JsonValue *answer = json_get(f->reply.result, "answer");
        if (answer && answer->type == JSON_ARRAY) {
            ByteBuf b = {0};
            JsonWriter w = json_writer(&b);
            json_write_value(&w, answer);
            Str text = str_dup(f->arena, (Str){(const char *)b.items, b.len});
            array_free(&b);
            return text;
        }
        os_sleep_ms(1);
    }
    return S("no answer");
}

// A server that asks for its "python" configuration gets the project's interpreter, under
// what the person's settings say, and hears when the interpreter changes.
TEST(lsp_python_interpreter_is_part_of_the_configuration) {
    Arena *a = arena_new(0);
    Fixture *f = setup_config(str_fmt(a, "{\"c\":{\"command\":[\"%s\",\"--utf8\"]}}", WYE_FAKE_LSP),
                              "/tmp/main.c", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    // No interpreter, no settings: nothing to say.
    CHECK_STR(configured(f, "python"), S("[null]"));
    CHECK_STR(server_log(f), S(""));
    lsp_set_python(f->mgr, "/p/.venv/bin/python");
    CHECK_STR(server_log(f), S("didChangeConfiguration {\"settings\":{}}\n"));
    CHECK_STR(configured(f, "python"), S("[{\"pythonPath\":\"/p/.venv/bin/python\"}]"));
    CHECK_STR(configured(f, "python.pythonPath"), S("[\"/p/.venv/bin/python\"]"));
    CHECK_STR(configured(f, "python.analysis"), S("[null]"));
    CHECK_STR(configured(f, "pyright"), S("[null]"));
    // The same again changes nothing; another one, or none, is told.
    lsp_set_python(f->mgr, "/p/.venv/bin/python");
    CHECK_STR(server_log(f), S("didChangeConfiguration {\"settings\":{}}\n"));
    lsp_set_python(f->mgr, "/usr/bin/python3");
    CHECK_STR(configured(f, "python"), S("[{\"pythonPath\":\"/usr/bin/python3\"}]"));
    lsp_set_python(f->mgr, "");
    CHECK_STR(configured(f, "python"), S("[null]"));
    lsp_set_python(f->mgr, NULL);
    CHECK_STR(server_log(f), S("didChangeConfiguration {\"settings\":{}}\n"
                               "didChangeConfiguration {\"settings\":{}}\n"
                               "didChangeConfiguration {\"settings\":{}}\n"));
    teardown(f);

    // The person's settings win, and keep their other members.
    f = setup_config(
        str_fmt(a,
                "{\"c\":{\"command\":[\"%s\",\"--utf8\"],\"settings\":{\"python\":{\"analysis\":"
                "{\"typeCheckingMode\":\"strict\"}},\"other\":1}}}",
                WYE_FAKE_LSP),
        "/tmp/main.c", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    lsp_set_python(f->mgr, "/p/.venv/bin/python"); // it has not asked yet: not told
    CHECK_STR(configured(f, "python"),
              S("[{\"pythonPath\":\"/p/.venv/bin/python\",\"analysis\":{\"typeCheckingMode\":"
                "\"strict\"}}]"));
    CHECK_STR(configured(f, "python.analysis"), S("[{\"typeCheckingMode\":\"strict\"}]"));
    CHECK_STR(configured(f, "other"), S("[1]"));
    CHECK(str_find(server_log(f), S("/usr/bin/python3")) == STR_NPOS);
    CHECK_EQ(str_find(server_log(f), S("didChangeConfiguration {\"settings\":{\"python\"")), 0);
    lsp_set_python(f->mgr, "/usr/bin/python3");
    Str log = server_log(f);
    usize second = str_find(str_sub(log, 1, log.len), S("didChangeConfiguration"));
    CHECK(second != STR_NPOS);
    teardown(f);

    f = setup_config(
        str_fmt(a,
                "{\"c\":{\"command\":[\"%s\",\"--utf8\"],\"settings\":{\"python\":{\"pythonPath\":"
                "\"/mine/python\"}}}}",
                WYE_FAKE_LSP),
        "/tmp/main.c", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    lsp_set_python(f->mgr, "/p/.venv/bin/python");
    CHECK_STR(configured(f, "python"), S("[{\"pythonPath\":\"/mine/python\"}]"));
    CHECK_STR(configured(f, "python.pythonPath"), S("[\"/mine/python\"]"));
    teardown(f);

    // A "python" that is not an object is the person's to give as it is.
    f = setup_config(
        str_fmt(a, "{\"c\":{\"command\":[\"%s\",\"--utf8\"],\"settings\":{\"python\":7}}}",
                WYE_FAKE_LSP),
        "/tmp/main.c", S("int a;\n"));
    WAIT_FOR(f, lsp_doc_ready(f->doc));
    lsp_set_python(f->mgr, "/p/.venv/bin/python");
    CHECK_STR(configured(f, "python"), S("[7]"));
    teardown(f);
    arena_free(a);
}

// --- workspace edits that create, rename and delete files -------------------------

// A disk of a few paths: a trailing slash marks a folder.
static LspPathState fake_disk(void *user, Str path) {
    for (const char *const *p = user; *p; p++) {
        Str have = str_from_cstr(*p);
        bool dir = str_ends_with(have, S("/"));
        if (dir) have = str_sub(have, 0, have.len - 1);
        if (str_eq(have, path)) return (LspPathState){true, dir};
    }
    return (LspPathState){0};
}

static bool plan(Arena *a, const char *json, const char *const *disk, LspWorkspaceEdit *we,
                 LspEditPlan *out, Str *error) {
    const JsonValue *v = json_parse(a, str_from_cstr(json), NULL);
    *error = (Str){0};
    return lsp_parse_workspace_edit(v, true, a, we) &&
           lsp_plan_workspace_edit(we, fake_disk, (void *)disk, a, out, error);
}

#define EDIT_OF(uri)                                                                               \
    "{\"textDocument\":{\"uri\":\"" uri "\",\"version\":null},\"edits\":["                         \
    "{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}},"    \
    "\"newText\":\"x\"}]}"

TEST(lsp_workspace_edit_reads_file_operations) {
    Arena *a = arena_new(0);
    const JsonValue *v = json_parse(
        a,
        S("{\"documentChanges\":[{\"kind\":\"create\",\"uri\":\"file:///p/new.py\","
          "\"options\":{\"overwrite\":true}}," EDIT_OF(
              "file:///p/new.py") ","
                                  "{\"kind\":\"rename\",\"oldUri\":\"file:///p/"
                                  "a.py\",\"newUri\":\"file:///p/b.py\","
                                  "\"options\":{\"ignoreIfExists\":true}}," EDIT_OF(
                                      "file:///p/new.py") ","
                                                          "{\"kind\":\"delete\",\"uri\":\"file:///"
                                                          "p/old\",\"options\":{\"recursive\":true,"
                                                          "\"ignoreIfNotExists\":true}}]}"),
        NULL);
    LspWorkspaceEdit we;
    CHECK(lsp_parse_workspace_edit(v, true, a, &we));
    CHECK_EQ(we.op_count, 3);
    CHECK_EQ(we.count, 1);
    CHECK_EQ(we.files[0].count, 2); // both edits of new.py, at its first step
    CHECK_EQ(we.step_count, 4);
    CHECK(we.steps[0].is_op && !we.steps[1].is_op && we.steps[2].is_op && we.steps[3].is_op);
    CHECK(we.ops[0].kind == LSP_OP_CREATE && we.ops[0].overwrite && !we.ops[0].ignore_if_exists);
    CHECK_STR(we.ops[0].path, S("/p/new.py"));
    CHECK(we.ops[1].kind == LSP_OP_RENAME && we.ops[1].ignore_if_exists && !we.ops[1].overwrite);
    CHECK_STR(we.ops[1].path, S("/p/a.py"));
    CHECK_STR(we.ops[1].to, S("/p/b.py"));
    CHECK(we.ops[2].kind == LSP_OP_DELETE && we.ops[2].recursive && we.ops[2].ignore_if_missing);
    CHECK_STR(we.ops[2].path, S("/p/old"));
    // An unknown kind, or an operation without its path, is a malformed edit.
    const char *bad[] = {
        "{\"documentChanges\":[{\"kind\":\"chmod\",\"uri\":\"file:///p/a\"}]}",
        "{\"documentChanges\":[{\"kind\":\"create\"}]}",
        "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/a\"}]}",
        "{\"documentChanges\":[{\"kind\":\"rename\",\"newUri\":\"file:///p/a\"}]}",
        "{\"documentChanges\":[{\"kind\":\"delete\",\"uri\":\"http://p/a\"}]}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK(!lsp_parse_workspace_edit(json_parse(a, str_from_cstr(bad[i]), NULL), true, a, &we));
    arena_free(a);
}

TEST(lsp_workspace_edit_plan_follows_the_steps) {
    Arena *a = arena_new(0);
    const char *disk[] = {"/p/a.py", "/p/b.py", "/p/src/", "/p/src/m.py", NULL};
    LspWorkspaceEdit we;
    LspEditPlan pl;
    Str error;
    // A file created, then written: its text starts empty.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"create\",\"uri\":\"file:///p/n.py\"}," EDIT_OF(
                   "file:///p/n.py") "]}",
               disk, &we, &pl, &error));
    CHECK_EQ(pl.origin[0].len, 0);
    // A file written, then renamed, then written under its new name: one text, from a.py.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\","
               "\"newUri\":\"file:///p/c.py\"}," EDIT_OF("file:///p/c.py") "]}",
               disk, &we, &pl, &error));
    CHECK_STR(pl.origin[0], S("/p/a.py"));
    // A folder renamed: what is inside it moves along.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/src\","
               "\"newUri\":\"file:///p/lib\"}," EDIT_OF("file:///p/lib/m.py") "]}",
               disk, &we, &pl, &error));
    CHECK_STR(pl.origin[0], S("/p/src/m.py"));
    // ... and is no longer at its old place.
    CHECK(!plan(a,
                "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/src\","
                "\"newUri\":\"file:///p/lib\"}," EDIT_OF("file:///p/src/m.py") "]}",
                disk, &we, &pl, &error));
    CHECK_STR(error, S("/p/src/m.py is not there to change"));
    // Edits for a file that is not there, or that was deleted.
    CHECK(
        !plan(a, "{\"documentChanges\":[" EDIT_OF("file:///p/zz.py") "]}", disk, &we, &pl, &error));
    CHECK(!plan(a,
                "{\"documentChanges\":[{\"kind\":\"delete\",\"uri\":\"file:///p/b.py\"}," EDIT_OF(
                    "file:///p/b.py") "]}",
                disk, &we, &pl, &error));
    CHECK(!plan(a,
                "{\"documentChanges\":[{\"kind\":\"delete\",\"uri\":\"file:///p/src\","
                "\"options\":{\"recursive\":true}}," EDIT_OF("file:///p/src/m.py") "]}",
                disk, &we, &pl, &error));
    CHECK(!plan(a, "{\"documentChanges\":[" EDIT_OF("file:///p/src") "]}", disk, &we, &pl, &error));
    // Edits of a file inside a file just made.
    CHECK(!plan(a,
                "{\"documentChanges\":[{\"kind\":\"create\",\"uri\":\"file:///p/zz\"}," EDIT_OF(
                    "file:///p/zz/x") "]}",
                disk, &we, &pl, &error));
    // An older name of the file, after a rename, then renamed back.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\","
               "\"newUri\":\"file:///p/c.py\"},{\"kind\":\"rename\",\"oldUri\":\"file:///p/c.py\","
               "\"newUri\":\"file:///p/a.py\"}," EDIT_OF("file:///p/a.py") "]}",
               disk, &we, &pl, &error));
    CHECK_STR(pl.origin[0], S("/p/a.py"));
    // The text of a file created over another one is empty again.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"create\",\"uri\":\"file:///p/a.py\","
               "\"options\":{\"overwrite\":true}}," EDIT_OF("file:///p/a.py") "]}",
               disk, &we, &pl, &error));
    CHECK_EQ(pl.origin[0].len, 0);
    arena_free(a);
}

TEST(lsp_workspace_edit_plan_options) {
    Arena *a = arena_new(0);
    const char *disk[] = {"/p/a.py", "/p/b.py", "/p/src/", NULL};
    LspWorkspaceEdit we;
    LspEditPlan pl;
    Str error;
    struct {
        const char *op;
        bool ok, skip;
        const char *error;
    } cases[] = {
        {"{\"kind\":\"create\",\"uri\":\"file:///p/a.py\"}", false, false,
         "/p/a.py already exists"},
        {"{\"kind\":\"create\",\"uri\":\"file:///p/a.py\",\"options\":{\"ignoreIfExists\":true}}",
         true, true, NULL},
        {"{\"kind\":\"create\",\"uri\":\"file:///p/a.py\",\"options\":{\"overwrite\":true,"
         "\"ignoreIfExists\":true}}",
         true, false, NULL},
        {"{\"kind\":\"create\",\"uri\":\"file:///p/src\",\"options\":{\"overwrite\":true}}", false,
         false, "/p/src is a folder"},
        {"{\"kind\":\"create\",\"uri\":\"file:///p/src\",\"options\":{\"ignoreIfExists\":true}}",
         true, true, NULL},
        {"{\"kind\":\"create\",\"uri\":\"file:///p/new\"}", true, false, NULL},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/zz\",\"newUri\":\"file:///p/c\"}", false,
         false, "/p/zz is not there to rename"},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\",\"newUri\":\"file:///p/b.py\"}", false,
         false, "/p/b.py already exists"},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\",\"newUri\":\"file:///p/b.py\","
         "\"options\":{\"ignoreIfExists\":true}}",
         true, true, NULL},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\",\"newUri\":\"file:///p/b.py\","
         "\"options\":{\"overwrite\":true}}",
         true, false, NULL},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\",\"newUri\":\"file:///p/src\","
         "\"options\":{\"overwrite\":true}}",
         false, false, "/p/src already exists"},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/src\",\"newUri\":\"file:///p/src/in\"}",
         false, false, "/p/src cannot move into itself"},
        {"{\"kind\":\"rename\",\"oldUri\":\"file:///p/src\",\"newUri\":\"file:///p/src\"}", false,
         false, "/p/src cannot move into itself"},
        {"{\"kind\":\"delete\",\"uri\":\"file:///p/zz\"}", false, false,
         "/p/zz is not there to delete"},
        {"{\"kind\":\"delete\",\"uri\":\"file:///p/zz\",\"options\":{\"ignoreIfNotExists\":true}}",
         true, true, NULL},
        {"{\"kind\":\"delete\",\"uri\":\"file:///p/src\"}", false, false, "/p/src is a folder"},
        {"{\"kind\":\"delete\",\"uri\":\"file:///p/src\",\"options\":{\"recursive\":true}}", true,
         false, NULL},
        {"{\"kind\":\"delete\",\"uri\":\"file:///p/a.py\"}", true, false, NULL},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        const char *json = str_cstr(a, str_fmt(a, "{\"documentChanges\":[%s]}", cases[i].op));
        bool ok = plan(a, json, disk, &we, &pl, &error);
        if (ok != cases[i].ok) test_fail(__FILE__, __LINE__, "case %zu: %s", i, cases[i].op);
        if (ok && pl.skip[0] != cases[i].skip)
            test_fail(__FILE__, __LINE__, "case %zu: skip %d", i, pl.skip[0]);
        if (!ok && cases[i].error) CHECK_STR(error, str_from_cstr(cases[i].error));
    }
    // A step left out changes nothing: the file is still where it was.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\","
               "\"newUri\":\"file:///p/b.py\",\"options\":{\"ignoreIfExists\":true}}," EDIT_OF(
                   "file:///p/a.py") "]}",
               disk, &we, &pl, &error));
    CHECK_STR(pl.origin[0], S("/p/a.py"));
    // Overwritten by a rename: the text is the renamed file's.
    CHECK(plan(a,
               "{\"documentChanges\":[{\"kind\":\"rename\",\"oldUri\":\"file:///p/a.py\","
               "\"newUri\":\"file:///p/b.py\",\"options\":{\"overwrite\":true}}," EDIT_OF(
                   "file:///p/b.py") "]}",
               disk, &we, &pl, &error));
    CHECK_STR(pl.origin[0], S("/p/a.py"));
    arena_free(a);
}
