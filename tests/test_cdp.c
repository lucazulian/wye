// Tests of browser/cdp (the protocol's framing and messages) and of browser/snapshot (a page's
// accessibility tree as the text an agent reads), on texts written here: no browser runs.
#include "test.h"

#include "base/json.h"
#include "browser/cdp.h"
#include "browser/snapshot.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void feed(CdpReader *r, const char *bytes, usize len) {
    cdp_reader_feed(r, (const u8 *)bytes, len);
}

TEST(cdp_reader_gives_whole_messages_only) {
    CdpReader r = {0};
    Str m;
    CHECK(!cdp_reader_next(&r, &m));
    feed(&r, "{\"id\":1", 7);
    CHECK(!cdp_reader_next(&r, &m));
    feed(&r, "}\0{\"a\"", 6);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("{\"id\":1}"));
    CHECK(!cdp_reader_next(&r, &m));
    feed(&r, ":2}\0\0x\0", 7);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("{\"a\":2}"));
    // An empty message is one too: the caller drops it as it drops what is not JSON.
    CHECK(cdp_reader_next(&r, &m));
    CHECK_EQ(m.len, 0);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("x"));
    CHECK(!cdp_reader_next(&r, &m));
    CHECK(!r.broken);
    cdp_reader_free(&r);
}

TEST(cdp_reader_gives_up_on_a_message_with_no_end) {
    CdpReader r = {0};
    Str m;
    usize chunk = MB(1);
    char *bytes = malloc(chunk);
    memset(bytes, 'a', chunk);
    for (usize sent = 0; sent <= CDP_MESSAGE_MAX; sent += chunk) feed(&r, bytes, chunk);
    CHECK(!cdp_reader_next(&r, &m));
    CHECK(r.broken);
    // Nothing is kept of it, and nothing that follows is read.
    CHECK(r.bytes.len <= CDP_MESSAGE_MAX + chunk);
    feed(&r, "\0{}\0", 4);
    CHECK(!cdp_reader_next(&r, &m));
    free(bytes);
    cdp_reader_free(&r);
}

TEST(cdp_reader_takes_a_message_of_the_bound_and_none_longer) {
    usize max = CDP_MESSAGE_MAX;
    char *bytes = malloc(max + 3);
    memset(bytes, 'a', max + 3);
    Str m;

    // Exactly the bound, with its end in a later piece: waited for, then given.
    CdpReader r = {0};
    feed(&r, bytes, max);
    CHECK(!cdp_reader_next(&r, &m));
    CHECK(!r.broken);
    feed(&r, "\0", 1);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_EQ(m.len, max);
    cdp_reader_free(&r);

    // One byte more with no end in sight: given up.
    r = (CdpReader){0};
    feed(&r, bytes, max + 1);
    CHECK(!cdp_reader_next(&r, &m));
    CHECK(r.broken);
    CHECK_EQ(r.bytes.len, 0);
    cdp_reader_free(&r);

    // One byte more that does end: given up as well, and the bytes let go.
    r = (CdpReader){0};
    bytes[max + 1] = 0;
    feed(&r, bytes, max + 2);
    m = S("untouched");
    CHECK(!cdp_reader_next(&r, &m));
    CHECK_STR(m, S("untouched"));
    CHECK(r.broken);
    CHECK_EQ(r.bytes.len, 0);
    feed(&r, "{}\0", 3);
    CHECK_EQ(r.bytes.len, 0);
    CHECK(!cdp_reader_next(&r, &m));
    cdp_reader_free(&r);
    bytes[max + 1] = 'a';

    // The bound is on one message, not on what came before it in the same piece.
    r = (CdpReader){0};
    bytes[1] = 0;
    feed(&r, bytes, max + 1); // "a", then max - 1 bytes of a message not ended yet
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("a"));
    CHECK(!cdp_reader_next(&r, &m));
    CHECK(!r.broken);
    feed(&r, "\0", 1);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_EQ(m.len, max - 1);
    cdp_reader_free(&r);

    r = (CdpReader){0};
    bytes[max + 2] = 0;
    feed(&r, bytes, max + 3); // "a", then a whole message of max bytes
    CHECK(cdp_reader_next(&r, &m));
    CHECK(cdp_reader_next(&r, &m));
    CHECK_EQ(m.len, max);
    CHECK(!r.broken);
    cdp_reader_free(&r);
    free(bytes);
}

TEST(cdp_reader_keeps_only_what_was_not_given_yet) {
    CdpReader r = {0};
    Str m;
    for (u32 i = 0; i < 1000; i++) {
        feed(&r, "{\"id\":1}\0", 9);
        CHECK(cdp_reader_next(&r, &m));
        CHECK_STR(m, S("{\"id\":1}"));
    }
    CHECK(r.bytes.len <= 18);
    // A piece of no bytes changes nothing, not even where the next message starts.
    feed(&r, "x", 0);
    CHECK(!cdp_reader_next(&r, &m));
    feed(&r, "ab\0", 3);
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("ab"));
    cdp_reader_free(&r);
}

TEST(cdp_parse_takes_the_ids_this_side_makes_and_gives_one_object) {
    Arena *a = arena_new(0);
    CdpMessage m;
    CHECK(cdp_parse(a, S("{\"id\":1}"), &m));
    CHECK_EQ(m.id, 1);
    CHECK(cdp_parse(a, S("{\"id\":4294967295}"), &m));
    CHECK_EQ(m.id, 4294967295u);
    CHECK(!cdp_parse(a, S("{\"id\":1,\"sessionId\":5}"), &m));
    CHECK(!cdp_parse(a, S("{\"method\":\"Page.x\",\"sessionId\":[]}"), &m));
    // Whichever a caller reads, `result` or `params`, it is the message's one object.
    CHECK(cdp_parse(a, S("{\"id\":2,\"result\":{\"k\":1}}"), &m));
    CHECK(m.params == m.result && json_get(m.params, "k") != NULL);
    CHECK(cdp_parse(a, S("{\"method\":\"Page.x\",\"params\":{\"k\":1}}"), &m));
    CHECK(m.result == m.params && json_get(m.result, "k") != NULL);
    arena_free(a);
}

static void woken(void *user) {
    atomic_fetch_add((atomic_int *)user, 1);
}

// Waits until the connection's thread says something came, or the stream ended.
static void until_woken(atomic_int *wakes, int seen) {
    for (u32 i = 0; i < 5000 && atomic_load(wakes) == seen; i++) os_sleep_ms(1);
}

TEST(cdp_connection_numbers_requests_and_reads_what_comes) {
    int to_cdp[2], from_cdp[2];
    CHECK(pipe(to_cdp) == 0 && pipe(from_cdp) == 0);
    atomic_int wakes = 0;
    Cdp *c = cdp_open(to_cdp[0], from_cdp[1], woken, &wakes);
    CHECK(c != NULL);
    Arena *a = arena_new(0);
    CdpMessage m;

    // Requests are numbered from 1, and written whole.
    CHECK_EQ(cdp_send(c, S(""), "Page.enable", S("")), 1);
    CHECK_EQ(cdp_send(c, S("S"), "Page.navigate", S("{\"url\":\"about:blank\"}")), 2);
    Str want = S("{\"id\":1,\"method\":\"Page.enable\"}\0"
                 "{\"id\":2,\"method\":\"Page.navigate\",\"sessionId\":\"S\","
                 "\"params\":{\"url\":\"about:blank\"}}\0");
    char got[256];
    usize have = 0;
    while (have < want.len) {
        ssize_t n = read(from_cdp[0], got + have, sizeof got - have);
        if (n <= 0) break;
        have += (usize)n;
    }
    CHECK_STR(((Str){got, have}), want);

    // What is no message is counted and passed over; the message after it is given at once.
    CHECK(!cdp_next(c, a, &m));
    CHECK(!cdp_closed(c));
    Str sent = S("junk\0{\"id\":2,\"result\":{}}\0");
    CHECK_EQ(write(to_cdp[1], sent.ptr, sent.len), (ssize_t)sent.len);
    until_woken(&wakes, 0);
    CHECK(cdp_next(c, a, &m));
    CHECK_EQ(m.id, 2);
    CHECK_EQ(cdp_dropped(c), 1);
    CHECK(!cdp_next(c, a, &m));
    CHECK(!cdp_closed(c));

    // The other side gone: closed, and said so again whenever asked.
    close(to_cdp[1]);
    for (u32 i = 0; i < 5000 && !cdp_closed(c); i++) {
        CHECK(!cdp_next(c, a, &m));
        os_sleep_ms(1);
    }
    CHECK(cdp_closed(c));
    CHECK(!cdp_next(c, a, &m));
    cdp_close(c);
    cdp_close(NULL);
    close(from_cdp[0]);
    arena_free(a);
}

TEST(cdp_connection_gives_up_on_a_stream_with_a_message_too_long) {
    int to_cdp[2], from_cdp[2];
    CHECK(pipe(to_cdp) == 0 && pipe(from_cdp) == 0);
    atomic_int wakes = 0;
    Cdp *c = cdp_open(to_cdp[0], from_cdp[1], woken, &wakes);
    Arena *a = arena_new(0);
    CdpMessage m;
    usize chunk = KB(512), total = CDP_MESSAGE_MAX + chunk;
    char *bytes = malloc(chunk);
    memset(bytes, 'a', chunk);
    bool wrote = true;
    for (usize done = 0; done < total && wrote; done += chunk)
        wrote = write(to_cdp[1], bytes, chunk) == (ssize_t)chunk;
    CHECK(wrote);
    for (u32 i = 0; i < 20000 && !cdp_closed(c); i++) {
        CHECK(!cdp_next(c, a, &m));
        os_sleep_ms(1);
    }
    // The other side is still there: it is the stream that was given up.
    CHECK(cdp_closed(c));
    CHECK(!cdp_next(c, a, &m));
    free(bytes);
    cdp_close(c);
    close(to_cdp[1]);
    close(from_cdp[0]);
    arena_free(a);
}

TEST(cdp_parse_reads_answers_and_events) {
    Arena *a = arena_new(0);
    CdpMessage m;
    CHECK(cdp_parse(a, S("{\"id\":7,\"result\":{\"frameId\":\"F\"},\"sessionId\":\"S1\"}"), &m));
    CHECK(!m.event && !m.failed);
    CHECK_EQ(m.id, 7);
    CHECK_STR(m.session, S("S1"));
    CHECK_STR(json_str(json_get(m.result, "frameId"), S("")), S("F"));
    CHECK(cdp_parse(a, S("{\"id\":8,\"error\":{\"code\":-32000,\"message\":\"No node\"}}"), &m));
    CHECK(m.failed && !m.event);
    CHECK_EQ(m.id, 8);
    CHECK_STR(m.error, S("No node"));
    CHECK_EQ(m.session.len, 0);
    CHECK(m.result != NULL);
    CHECK(cdp_parse(a, S("{\"method\":\"Page.loadEventFired\",\"params\":{\"timestamp\":1}}"), &m));
    CHECK(m.event);
    CHECK_STR(m.method, S("Page.loadEventFired"));
    CHECK(json_get(m.params, "timestamp") != NULL);
    // An event with no params, an answer with no result: objects all the same.
    CHECK(cdp_parse(a, S("{\"method\":\"Target.x\"}"), &m));
    CHECK(m.event && m.params && m.params->type == JSON_OBJECT);
    CHECK(cdp_parse(a, S("{\"id\":9}"), &m));
    CHECK(!m.event && m.result && m.result->type == JSON_OBJECT);
    CHECK(cdp_parse(a, S("{\"id\":9,\"result\":[1]}"), &m));
    CHECK(m.result->type == JSON_OBJECT);
    arena_free(a);
}

TEST(cdp_parse_refuses_what_is_no_message) {
    static const char *const k_bad[] = {
        "",
        "nonsense",
        "[]",
        "7",
        "{}",
        "{\"id\":0}",
        "{\"id\":-1}",
        "{\"id\":1.5}",
        "{\"id\":\"7\"}",
        "{\"id\":4294967296}",
        "{\"id\":1e30}",
        "{\"method\":7}",
        "{\"method\":\"\"}",
        "{\"id\":1,\"result\":{}",
    };
    Arena *a = arena_new(0);
    CdpMessage m;
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++) CHECK(!cdp_parse(a, str_from_cstr(k_bad[i]), &m));
    arena_free(a);
}

TEST(cdp_write_makes_a_request_the_reader_gives_back) {
    ByteBuf out = {0};
    cdp_write(&out, 3, S(""), "Target.getTargets", S(""));
    cdp_write(&out, 4, S("S\"1"), "Page.navigate", S("{\"url\":\"http://a.test/\"}"));
    CdpReader r = {0};
    cdp_reader_feed(&r, out.items, out.len);
    Str m;
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("{\"id\":3,\"method\":\"Target.getTargets\"}"));
    CHECK(cdp_reader_next(&r, &m));
    CHECK_STR(m, S("{\"id\":4,\"method\":\"Page.navigate\",\"sessionId\":\"S\\\"1\","
                   "\"params\":{\"url\":\"http://a.test/\"}}"));
    CHECK(!cdp_reader_next(&r, &m));
    cdp_reader_free(&r);
    array_free(&out);
}

// --- the snapshot ----------------------------------------------------------------------------

static const JsonValue *tree(Arena *a, const char *text) {
    Str error;
    const JsonValue *v = json_parse(a, str_dup(a, str_from_cstr(text)), &error);
    CHECK(v != NULL);
    return v;
}

#define AX(id, backend, role, name, rest, children)                                                \
    "{\"nodeId\":\"" id "\",\"backendDOMNodeId\":" backend ",\"role\":{\"value\":\"" role          \
    "\"},\"name\":{\"value\":\"" name "\"}" rest ",\"childIds\":[" children "]}"

#define SMALL_TREE                                                                                 \
    "[" AX("1", "1", "RootWebArea", "T", "", "\"2\",\"3\",\"6\"") "," AX(                          \
        "2", "10", "heading", "Title",                                                             \
        ",\"properties\":[{\"name\":\"level\",\"value\":{\"value\":2}}]",                          \
        "") "," AX("3", "11", "generic", "", "",                                                   \
                   "\"4\",\"5\"") "," AX("4", "12", "textbox", "Name",                             \
                                         ",\"value\":{\"value\":\"Ada\"}",                         \
                                         "") "," AX("5", "13", "textbox", "Password",              \
                                                    ",\"value\":{\"value\":\"hunter2\"}",          \
                                                    "") "," AX("6", "14", "button", "Go",          \
                                                               ",\"ignored\":true",                \
                                                               "\"7\"") "," AX("7", "15", "link",  \
                                                                               "More", "", "") "]"

TEST(snapshot_writes_the_tree_as_lines_with_references) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    u32 protected[] = {13};
    SnapshotOptions o = {
        .title = S("T"), .url = S("http://a.test/x"), .protected = protected, .protected_count = 1};
    Str text;
    const char *error = NULL;
    CHECK(snapshot_text(a, tree(a, SMALL_TREE), &o, &refs, &text, &error));
    // What has no role to speak of gives no line, and its children take its place; what the
    // browser ignores gives none either, and its children stay.
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  heading \"Title\" [e1] level=2\n"
                      "  textbox \"Name\" [e2] value=\"Ada\"\n"
                      "  textbox \"Password\" [e3] protected\n"
                      "  link \"More\" [e4]"));
    u32 node = 0;
    CHECK(snapshot_ref_node(&refs, S("e3"), &node) && node == 13);
    CHECK(snapshot_ref_node(&refs, S("[e1]"), &node) && node == 10);
    CHECK(snapshot_ref_node(&refs, S(" e4 "), &node) && node == 15);
    static const char *const k_bad[] = {"e0",  "e5",  "e",   "",     "3",
                                        "E3",  "e3x", "e-1", "e03x", "e99999999999999999999",
                                        "[e3", "e 3"};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++)
        CHECK(!snapshot_ref_node(&refs, str_from_cstr(k_bad[i]), &node));
    // Taken again, every element keeps its reference.
    Str again;
    CHECK(snapshot_text(a, tree(a, SMALL_TREE), &o, &refs, &again, &error));
    CHECK_STR(again, text);
    // One part of the page.
    o.root = 11;
    CHECK(snapshot_text(a, tree(a, SMALL_TREE), &o, &refs, &text, &error));
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  textbox \"Name\" [e2] value=\"Ada\"\n"
                      "  textbox \"Password\" [e3] protected"));
    o.root = 999;
    CHECK(!snapshot_text(a, tree(a, SMALL_TREE), &o, &refs, &text, &error));
    CHECK(error && strstr(error, "no longer in the page"));
    // Another document: what was given names nothing, and numbers are not given twice.
    snapshot_refs_reset(&refs);
    CHECK(!snapshot_ref_node(&refs, S("e3"), &node));
    CHECK_EQ(snapshot_ref_of(&refs, 13), 5);
    CHECK_EQ(snapshot_ref_of(&refs, 13), 5);
    CHECK(snapshot_ref_node(&refs, S("e5"), &node) && node == 13);
    CHECK(!snapshot_ref_node(&refs, S("e4"), &node));
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_refuses_what_is_no_tree) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/")};
    Str text;
    const char *error = NULL;
    CHECK(!snapshot_text(a, NULL, &o, &refs, &text, &error));
    CHECK(error && strstr(error, "no accessibility tree"));
    CHECK(!snapshot_text(a, tree(a, "{}"), &o, &refs, &text, &error));
    CHECK(!snapshot_text(a, tree(a, "[]"), &o, &refs, &text, &error));
    // Nodes that are not nodes are passed over.
    CHECK(snapshot_text(
        a, tree(a, "[7,\"x\",{},{\"nodeId\":3}," AX("1", "1", "RootWebArea", "", "", "") "]"), &o,
        &refs, &text, &error));
    CHECK_STR(text, S("page \"T\" http://a.test/"));
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_survives_a_tree_that_loops_and_one_too_deep) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/")};
    Str text;
    const char *error = NULL;
    CHECK(snapshot_text(
        a,
        tree(a, "[" AX("1", "1", "RootWebArea", "", "", "\"2\"") "," AX(
                    "2", "2", "button", "A", "",
                    "\"3\",\"2\",\"1\"") "," AX("3", "3", "button", "B", "", "\"2\",\"9\"") "]"),
        &o, &refs, &text, &error));
    CHECK_STR(text, S("page \"T\" http://a.test/\n  button \"A\" [e1]\n    button \"B\" [e2]"));
    // A chain of 200: the indentation stops growing, the lines do not.
    ByteBuf deep = {0};
    array_push(&deep, '[');
    for (int i = 1; i <= 200; i++) {
        char node[256];
        int n = snprintf(node, sizeof node,
                         "%s{\"nodeId\":\"%d\",\"backendDOMNodeId\":%d,\"role\":{\"value\":\"%s\"},"
                         "\"name\":{\"value\":\"n%d\"},\"childIds\":[\"%d\"]}",
                         i > 1 ? "," : "", i, i, i == 1 ? "RootWebArea" : "group", i, i + 1);
        array_append(&deep, (const u8 *)node, (usize)n);
    }
    array_push(&deep, ']');
    array_push(&deep, 0);
    snapshot_refs_reset(&refs);
    CHECK(snapshot_text(a, tree(a, (const char *)deep.items), &o, &refs, &text, &error));
    usize widest = 0, lines = 1;
    for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
    for (usize i = 0; i < text.len;) {
        usize spaces = 0;
        while (i < text.len && text.ptr[i] == ' ') spaces++, i++;
        widest = MAX(widest, spaces);
        while (i < text.len && text.ptr[i] != '\n') i++;
        i++;
    }
    CHECK_EQ(lines, 200);
    CHECK_EQ(widest, 2 * SNAPSHOT_DEPTH_MAX);
    array_free(&deep);
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_is_cut_at_its_bound_with_a_line_that_says_so) {
    Arena *a = arena_new(0);
    ByteBuf big = {0};
    const char *root = "[{\"nodeId\":\"0\",\"backendDOMNodeId\":1,\"role\":{\"value\":"
                       "\"RootWebArea\"},\"childIds\":[";
    array_append(&big, (const u8 *)root, strlen(root));
    for (int i = 1; i <= 3000; i++) {
        char id[16];
        int n = snprintf(id, sizeof id, "%s\"%d\"", i > 1 ? "," : "", i);
        array_append(&big, (const u8 *)id, (usize)n);
    }
    array_append(&big, (const u8 *)"]}", 2);
    for (int i = 1; i <= 3000; i++) {
        char node[256];
        int n =
            snprintf(node, sizeof node,
                     ",{\"nodeId\":\"%d\",\"backendDOMNodeId\":%d,\"role\":{\"value\":\"button\"},"
                     "\"name\":{\"value\":\"Button number %d of many\"},\"childIds\":[]}",
                     i, 100 + i, i);
        array_append(&big, (const u8 *)node, (usize)n);
    }
    array_push(&big, ']');
    array_push(&big, 0);
    const JsonValue *nodes = tree(a, (const char *)big.items);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/")};
    Str text;
    const char *error = NULL;
    CHECK(snapshot_text(a, nodes, &o, &refs, &text, &error));
    CHECK(text.len <= SNAPSHOT_MAX);
    CHECK(str_find(text, S("\n... the snapshot is cut here: ")) != STR_NPOS);
    CHECK(str_ends_with(text,
                        S(" more lines. Give browser_snapshot a ref for one part of the page.")));
    // No reference is given for a line that was not written.
    u32 node;
    Str last = str_fmt(a, "e%u", (u32)refs.nodes.len);
    CHECK(snapshot_ref_node(&refs, last, &node));
    CHECK(str_find(text, str_fmt(a, "[%.*s]", STR_ARG(last))) != STR_NPOS);
    CHECK(refs.nodes.len < 3000);
    // A bound of the caller's.
    o.max = 400;
    snapshot_refs_reset(&refs);
    CHECK(snapshot_text(a, nodes, &o, &refs, &text, &error));
    CHECK(text.len <= 400);
    CHECK(str_find(text, S("button \"Button number 1 of many\"")) != STR_NPOS);
    CHECK(str_find(text, S("... the snapshot is cut here: ")) != STR_NPOS);
    array_free(&big);
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_quote_keeps_a_name_on_one_line) {
    Arena *a = arena_new(0);
    CHECK_STR(snapshot_quote(a, S("Sign in")), S("\"Sign in\""));
    CHECK_STR(snapshot_quote(a, S("a \"b\" \\ c")), S("\"a \\\"b\\\" \\\\ c\""));
    CHECK_STR(snapshot_quote(a, S("  two\r\n\tlines \x01\x7f here ")), S("\"two lines here\""));
    CHECK_STR(snapshot_quote(a, S("")), S("\"\""));
    CHECK_STR(snapshot_quote(a, S("bad \xff\xfe utf8")).len ? S("ok") : S(""), S("ok"));
    char longer[1000];
    memset(longer, 'x', sizeof longer);
    Str q = snapshot_quote(a, (Str){longer, sizeof longer});
    CHECK(q.len <= SNAPSHOT_NAME_MAX + 8);
    CHECK(str_ends_with(q, S("...\"")) || str_ends_with(q, S("\xe2\x80\xa6\"")));
    // Cut between characters, never inside one.
    char accents[600];
    for (usize i = 0; i + 1 < sizeof accents; i += 2)
        accents[i] = (char)0xc3, accents[i + 1] = (char)0xa9;
    q = snapshot_quote(a, (Str){accents, sizeof accents});
    CHECK(utf8_valid(q));
    arena_free(a);
}

TEST(snapshot_protected_finds_the_fields_whose_value_is_not_shown) {
    Arena *a = arena_new(0);
#define EL(id, name, attrs, kids)                                                                  \
    "{\"backendNodeId\":" id ",\"nodeName\":\"" name "\",\"attributes\":[" attrs                   \
    "],\"children\":[" kids "]}"
    const JsonValue *doc = tree(
        a,
        EL("1", "HTML", "",
           EL("2", "INPUT", "\"type\",\"password\"", "") "," EL("3", "INPUT", "\"type\",\"text\"", "") "," EL("4", "INPUT", "\"type\",\"PassWord\"", "") "," EL(
               "5", "INPUT",
               "\"autocomplete\",\"section-a  CC-Number\"",
               "") "," EL("6", "TEXTAREA", "\"autocomplete\",\"one-time-code\"",
                          "") "," EL("7", "INPUT",
                                     "\"autocomplete\",\"new-password\",\"type\",\"text\"",
                                     "") "," EL("8", "INPUT", "\"autocomplete\",\"username\"",
                                                "") "," EL("9", "DIV", "\"type\",\"password\"",
                                                           "") "," EL("10", "input",
                                                                      "\"autocomplete\",\"current-"
                                                                      "password\"",
                                                                      "") "," EL("11", "INPUT",
                                                                                 "\"data-type\","
                                                                                 "\"password\","
                                                                                 "\"name\","
                                                                                 "\"type\"",
                                                                                 "") "," EL("12",
                                                                                            "INPUT",
                                                                                            "\"auto"
                                                                                            "comple"
                                                                                            "te\","
                                                                                            "\"accc"
                                                                                            "-numbe"
                                                                                            "r\"",
                                                                                            "") ","
                                                                                                "{"
                                                                                                "\""
                                                                                                "ba"
                                                                                                "ck"
                                                                                                "en"
                                                                                                "dN"
                                                                                                "od"
                                                                                                "eI"
                                                                                                "d"
                                                                                                "\""
                                                                                                ":1"
                                                                                                "3,"
                                                                                                "\""
                                                                                                "no"
                                                                                                "de"
                                                                                                "Na"
                                                                                                "me"
                                                                                                "\""
                                                                                                ":"
                                                                                                "\""
                                                                                                "DI"
                                                                                                "V"
                                                                                                "\""
                                                                                                ","
                                                                                                "\""
                                                                                                "sh"
                                                                                                "ad"
                                                                                                "ow"
                                                                                                "Ro"
                                                                                                "ot"
                                                                                                "s"
                                                                                                "\""
                                                                                                ":"
                                                                                                "[" EL(
                                                                                                    "14",
                                                                                                    "#document-fragment",
                                                                                                    "",
                                                                                                    EL("15",
                                                                                                       "INPUT",
                                                                                                       "\"type\",\"password\"",
                                                                                                       "")) "]},"
                                                                                                            "{\"backendNodeId\":16,\"nodeName\":\"IFRAME\",\"contentDocument\":" EL(
                                                                                                                "17",
                                                                                                                "#document",
                                                                                                                "",
                                                                                                                EL("18",
                                                                                                                   "INPUT",
                                                                                                                   "\"autocomplete\",\"cc-csc\"",
                                                                                                                   "")) "}"));
#undef EL
    u32 *nodes = NULL;
    u32 n = snapshot_protected(a, doc, &nodes);
    static const u32 k_want[] = {2, 4, 5, 6, 7, 10, 15, 18};
    CHECK_EQ(n, ARRAY_LEN(k_want));
    for (u32 i = 0; i < ARRAY_LEN(k_want); i++) {
        bool found = false;
        for (u32 k = 0; k < n; k++) found |= nodes[k] == k_want[i];
        CHECK(found);
    }
    CHECK_EQ(snapshot_protected(a, NULL, &nodes), 0);
    CHECK_EQ(snapshot_protected(a, tree(a, "[1,2]"), &nodes), 0);
    arena_free(a);
}

// --- what the mutation runs asked for --------------------------------------------------------

#define PROP_OF(name, value) "{\"name\":\"" name "\",\"value\":{\"value\":" value "}}"

static Str snap(Arena *a, const char *nodes, SnapshotOptions *o, SnapshotRefs *refs) {
    Str text = S("");
    const char *error = NULL;
    CHECK(snapshot_text(a, tree(a, nodes), o, refs, &text, &error));
    return text;
}

TEST(snapshot_references_of_several_digits_and_at_their_bounds) {
    SnapshotRefs refs = {0};
    u32 node = 0;
    for (u32 i = 1; i <= 123; i++) CHECK_EQ(snapshot_ref_of(&refs, 1000 + i), i);
    CHECK(snapshot_ref_node(&refs, S("e12"), &node) && node == 1012);
    CHECK(snapshot_ref_node(&refs, S("[e123]"), &node) && node == 1123);
    CHECK(snapshot_ref_node(&refs, S("e100"), &node) && node == 1100);
    CHECK(!snapshot_ref_node(&refs, S("e124"), &node));
    CHECK(!snapshot_ref_node(&refs, S("[]"), &node));
    CHECK(!snapshot_ref_node(&refs, S("["), &node));
    CHECK(!snapshot_ref_node(&refs, S("[e12"), &node));
    snapshot_refs_free(&refs);

    // The longest reference there can be: e and ten digits.
    refs = (SnapshotRefs){.base = 4000000000u};
    CHECK_EQ(snapshot_ref_of(&refs, 7), 4000000001u);
    CHECK(snapshot_ref_node(&refs, S("e4000000001"), &node) && node == 7);
    CHECK(!snapshot_ref_node(&refs, S("e40000000010"), &node));
    snapshot_refs_free(&refs);

    // Numbers are given while a whole document's worth is left, and no further.
    refs = (SnapshotRefs){.base = UINT32_MAX - 2 * SNAPSHOT_REFS_MAX};
    CHECK(snapshot_ref_of(&refs, 7) != 0);
    snapshot_refs_free(&refs);
    refs = (SnapshotRefs){.base = UINT32_MAX - 2 * SNAPSHOT_REFS_MAX + 1};
    CHECK_EQ(snapshot_ref_of(&refs, 7), 0);
    snapshot_refs_free(&refs);
}

TEST(snapshot_protected_reads_every_attribute_and_every_part_of_the_document) {
    Arena *a = arena_new(0);
    u32 *found = NULL;
    const JsonValue *doc = tree(
        a, "{\"backendNodeId\":1,\"nodeName\":\"HTML\",\"children\":["
           // No attributes at all, and attributes that are no list.
           "{\"backendNodeId\":2,\"nodeName\":\"INPUT\"},"
           "{\"backendNodeId\":3,\"nodeName\":\"INPUT\",\"attributes\":\"type password\"},"
           // The pair that matters is the second, and a name alone at the end is no pair.
           "{\"backendNodeId\":4,\"nodeName\":\"INPUT\",\"attributes\":[\"name\",\"p\",\"type\","
           "\"password\",\"type\"]},"
           // Words that only start alike.
           "{\"backendNodeId\":5,\"nodeName\":\"INPUT\",\"attributes\":[\"tyre\",\"password\"]},"
           "{\"backendNodeId\":6,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"pineappl\"]},"
           "{\"backendNodeId\":7,\"nodeName\":\"INPUT\",\"attributes\":[\"autocomplete\","
           "\"cc-number billing\"]},"
           // Ids that are none.
           "{\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]},"
           "{\"backendNodeId\":0,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]},"
           "{\"backendNodeId\":4294967296,\"nodeName\":\"INPUT\",\"attributes\":[\"type\","
           "\"password\"]},"
           "{\"backendNodeId\":4294967295,\"nodeName\":\"INPUT\",\"attributes\":[\"type\","
           "\"password\"]},"
           "{\"backendNodeId\":8,\"nodeName\":\"TEMPLATE\",\"templateContent\":"
           "{\"backendNodeId\":9,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]}},"
           "{\"backendNodeId\":10,\"nodeName\":\"IFRAME\",\"contentDocument\":"
           "{\"backendNodeId\":11,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]}},"
           "{\"backendNodeId\":12,\"nodeName\":\"DIV\",\"pseudoElements\":["
           "{\"backendNodeId\":13,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]}]}"
           "]}");
    u32 n = snapshot_protected(a, doc, &found);
    u64 sum = 0;
    bool seen[14] = {false};
    for (u32 i = 0; i < n; i++) {
        sum += found[i];
        if (found[i] < 14) seen[found[i]] = true;
    }
    CHECK_EQ(n, 6);
    CHECK(seen[4] && seen[7] && seen[9] && seen[11] && seen[13]);
    CHECK_EQ(sum, 4 + 7 + 9 + 11 + 13 + 4294967295ull);
    CHECK_EQ(snapshot_protected(a, NULL, &found), 0);
    arena_free(a);
}

TEST(snapshot_quote_cuts_at_the_bound_and_between_characters) {
    Arena *a = arena_new(0);
    char text[SNAPSHOT_NAME_MAX + 8];
    memset(text, 'x', sizeof text);
    // Exactly the bound: whole. One more: cut, with the mark that says so.
    Str q = snapshot_quote(a, (Str){text, SNAPSHOT_NAME_MAX});
    CHECK_EQ(q.len, SNAPSHOT_NAME_MAX + 2);
    CHECK(str_ends_with(q, S("x\"")));
    q = snapshot_quote(a, (Str){text, SNAPSHOT_NAME_MAX + 1});
    CHECK_EQ(q.len, SNAPSHOT_NAME_MAX + 2 + 3);
    CHECK(str_ends_with(q, S("x\xe2\x80\xa6\"")));
    // A character of two bytes that starts within the bound is kept whole.
    memcpy(text + SNAPSHOT_NAME_MAX - 1, "\xc3\xa9yy", 4);
    q = snapshot_quote(a, (Str){text, SNAPSHOT_NAME_MAX + 3});
    CHECK(str_ends_with(q, S("x\xc3\xa9\xe2\x80\xa6\"")));
    CHECK_EQ(q.len, 1 + (SNAPSHOT_NAME_MAX - 1) + 2 + 3 + 1);
    // What is kept as it is, and what is a space.
    CHECK_STR(snapshot_quote(a, S("a\x1f"
                                  "b!c d")),
              S("\"a b!c d\""));
    // A name is read up to four times the bound before its spaces are counted.
    usize many = 4 * (usize)SNAPSHOT_NAME_MAX;
    char *spaces = arena_alloc_n(a, char, many + 2);
    memset(spaces, ' ', many + 2);
    spaces[many - 1] = 'k';
    spaces[many] = 'n';
    CHECK_STR(snapshot_quote(a, (Str){spaces, many + 2}), S("\"k\""));
    arena_free(a);
}

TEST(snapshot_says_what_a_node_is_and_leaves_out_what_says_nothing) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    u32 protected[] = {30};
    SnapshotOptions o = {
        .title = S("T"), .url = S("http://a.test/x"), .protected = protected, .protected_count = 1};
    Str text = snap(
        a,
        "[" AX("1", "1", "RootWebArea", "T", "",
               "\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\",\"9\",\"10\",\"11\",\"12\",\"13\",\"14\"")
        // Acted on: shown with no name. Not acted on and nameless: not shown.
        "," AX("2", "20", "button", "", "", "") "," AX("3", "21", "paragraph", "", "",
                                                       "\"30\"") "," AX("30", "22", "StaticText",
                                                                        "Read me", "", "")
        // A field shows its value even when empty; another role only one it has.
        "," AX("4", "23", "textbox", "", ",\"value\":{\"value\":\"\"}", "") "," AX(
            "5", "24", "checkbox", "Agree",
            ",\"value\":{\"value\":\"on\"},\"properties\":[" PROP_OF(
                "focused", "false") "," PROP_OF("checked", "\"true\"") "]",
            "") "," AX("6", "25", "checkbox", "Other",
                       ",\"properties\":[" PROP_OF("checked", "\"false\"") "]",
                       "") "," AX("7", "26", "checkbox", "Third",
                                  ",\"properties\":[" PROP_OF("checked", "\"mixed\"") "]",
                                  "") "," AX("8", "27", "checkbox", "Fourth",
                                             ",\"properties\":[" PROP_OF("checked", "true") "]",
                                             "") "," AX("9", "28", "slider", "Volume",
                                                        ",\"value\":{\"value\":2.5},\"properties\":"
                                                        "[" PROP_OF("disabled", "true") "," PROP_OF(
                                                            "readonly", "true") "]",
                                                        "") "," AX("10", "30", "group", "", "",
                                                                   "") "," AX("11", "31", "generic",
                                                                              "Named", "",
                                                                              "") "," AX("12", "32",
                                                                                         "my-role2 "
                                                                                         "`{@[za",
                                                                                         "Own", "",
                                                                                         "") "," AX("13",
                                                                                                    "33",
                                                                                                    "1-2",
                                                                                                    "Digits",
                                                                                                    "",
                                                                                                    "") "," AX("14",
                                                                                                               "34",
                                                                                                               "StaticText",
                                                                                                               "",
                                                                                                               "",
                                                                                                               "") "]",
        &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  button \"\" [e1]\n"
                      "  text \"Read me\"\n"
                      "  textbox \"\" [e2] value=\"\"\n"
                      "  checkbox \"Agree\" [e3] value=\"on\" checked\n"
                      "  checkbox \"Other\" [e4] unchecked\n"
                      "  checkbox \"Third\" [e5] mixed\n"
                      "  checkbox \"Fourth\" [e6] checked\n"
                      "  slider \"Volume\" [e7] value=\"2.5\" disabled readonly\n"
                      "  group \"\" [e8] protected\n"
                      "  generic \"Named\" [e9]\n"
                      "  myroleza \"Own\" [e10]"));
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_gives_a_reference_to_what_has_a_node_and_a_level_within_bounds) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/x")};
#define HEADING(id, backend, name, level)                                                          \
    AX(id, backend, "heading", name, ",\"properties\":[" PROP_OF("level", level) "]", "")
    Str text = snap(
        a,
        "[" AX("1", "9", "RootWebArea", "T", "", "\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\"") "," HEADING(
            "2", "1", "One",
            "1") "," HEADING("3", "0", "None",
                             "0") "," HEADING("4", "-4", "Less",
                                              "99") "," HEADING("5", "4294967295", "Last",
                                                                "100") "," HEADING("6",
                                                                                   "4294967296",
                                                                                   "Past",
                                                                                   "\"2\"") ","
                                                                                            "{\"nod"
                                                                                            "eId\":"
                                                                                            "\"7\","
                                                                                            "\"role"
                                                                                            "\":{"
                                                                                            "\"valu"
                                                                                            "e\":"
                                                                                            "\"butt"
                                                                                            "on\"},"
                                                                                            "\"name"
                                                                                            "\":{"
                                                                                            "\"valu"
                                                                                            "e\":"
                                                                                            "\"Bare"
                                                                                            "\"}}"
                                                                                            "," AX(
                                                                                                "8",
                                                                                                "5",
                                                                                                "AZ"
                                                                                                "a"
                                                                                                "z",
                                                                                                "Le"
                                                                                                "tt"
                                                                                                "er"
                                                                                                "s",
                                                                                                "",
                                                                                                "") "]",
        &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  heading \"One\" [e1] level=1\n"
                      "  heading \"None\"\n"
                      "  heading \"Less\" level=99\n"
                      "  heading \"Last\" [e2]\n"
                      "  heading \"Past\"\n"
                      "  button \"Bare\"\n"
                      "  AZaz \"Letters\" [e3]"));
    u32 node = 0;
    CHECK(snapshot_ref_node(&refs, S("e2"), &node) && node == 4294967295u);
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_writes_a_link_from_the_path_only_on_the_page_s_own_site) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/dir/page?q=1")};
#define LINK(id, backend, url)                                                                     \
    AX(id, backend, "link", "L", ",\"properties\":[" PROP_OF("url", "\"" url "\"") "]", "")
    const char *nodes =
        "[" AX("1", "1", "RootWebArea", "T", "", "\"2\",\"3\",\"4\",\"5\",\"6\",\"7\"") "," LINK("2", "2", "http://a.test/other?x=1") "," LINK(
            "3", "3",
            "http://a.test.evil/other") "," LINK("4", "4",
                                                 "http://a.test") "," LINK("5", "5",
                                                                           "https://a.test/"
                                                                           "secure") "," LINK("6",
                                                                                              "6",
                                                                                              "http"
                                                                                              "://"
                                                                                              "a."
                                                                                              "test"
                                                                                              "/a "
                                                                                              "b") "," AX("7",
                                                                                                          "7",
                                                                                                          "butt"
                                                                                                          "on",
                                                                                                          "B",
                                                                                                          ",\"p"
                                                                                                          "rope"
                                                                                                          "rtie"
                                                                                                          "s\":"
                                                                                                          "[" PROP_OF(
                                                                                                              "url",
                                                                                                              "\"http://a.test/no\"") "]",
                                                                                                          "") "]";
    Str text = snap(a, nodes, &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/dir/page?q=1\n"
                      "  link \"L\" [e1] -> /other?x=1\n"
                      "  link \"L\" [e2] -> http://a.test.evil/other\n"
                      "  link \"L\" [e3] -> http://a.test\n"
                      "  link \"L\" [e4] -> https://a.test/secure\n"
                      "  link \"L\" [e5] -> \"/a b\"\n"
                      "  button \"B\" [e6]"));
    // A page whose address is its site alone, and one that has no address of the web.
    o.url = S("http://a.test");
    text = snap(a, nodes, &o, &refs);
    CHECK(str_find(text, S("[e1] -> /other?x=1\n")) != STR_NPOS);
    CHECK(str_find(text, S("[e3] -> http://a.test\n")) != STR_NPOS);
    o.url = S("about:blank");
    text = snap(a, nodes, &o, &refs);
    CHECK(str_find(text, S("[e1] -> http://a.test/other?x=1\n")) != STR_NPOS);
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_does_not_say_twice_what_the_line_above_says) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/")};
    Str text = snap(
        a,
        "[" AX("1", "1", "RootWebArea", "T", "",
               "\"2\",\"6\"") "," AX("2", "2", "heading", "Hello there", "",
                                     "\"3\",\"4\"") "," AX("3", "3", "StaticText", "Hello", "", "")
        // Through a line that has no name, the name above still holds.
        "," AX("4", "4", "button", "", "", "\"5\",\"7\"") "," AX(
            "5", "5", "StaticText", "there", "", "") "," AX("7", "7", "StaticText", "Else", "", "")
        // The first of an id is the node.
        "," AX("6", "8", "button", "First", "", "") "," AX("6", "9", "button", "Second", "",
                                                           "") "]",
        &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/\n"
                      "  heading \"Hello there\" [e1]\n"
                      "    button \"\" [e2]\n"
                      "      text \"Else\"\n"
                      "  button \"First\" [e3]"));
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_fits_its_bound_to_the_byte) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/")};
    const char *nodes = "[" AX("1", "1", "RootWebArea", "T", "", "\"2\"") "," AX("2", "2", "button",
                                                                                 "B", "", "") "]";
    Str whole = S("page \"T\" http://a.test/\n  button \"B\" [e1]");
    // 120 bytes are kept for the line that says a snapshot is cut.
    o.max = 120 + whole.len + 1;
    CHECK_STR(snap(a, nodes, &o, &refs), whole);
    o.max = 120 + whole.len;
    snapshot_refs_reset(&refs);
    CHECK_STR(snap(a, nodes, &o, &refs),
              S("page \"T\" http://a.test/\n... the snapshot is cut here: 1 more line. Give "
                "browser_snapshot a ref for one part of the page."));
    // No room even for the first line.
    o.max = 100;
    CHECK_STR(snap(a, nodes, &o, &refs),
              S("... the snapshot is cut here: 2 more lines. Give browser_snapshot a ref for one "
                "part of the page."));
    snapshot_refs_free(&refs);
    arena_free(a);
}

TEST(snapshot_reference_is_a_number_as_it_was_written_and_within_what_was_given) {
    SnapshotRefs refs = {0};
    u32 node = 0;
    for (u32 i = 1; i <= SNAPSHOT_REFS_MAX; i++) CHECK(snapshot_ref_of(&refs, 100000 + i) == i);
    // A document has that many and no more.
    CHECK_EQ(snapshot_ref_of(&refs, 7), 0);
    CHECK(snapshot_ref_node(&refs, S("e20"), &node) && node == 100020);
    CHECK(!snapshot_ref_node(&refs, S("e1:"), &node));
    CHECK(!snapshot_ref_node(&refs, S("e1/"), &node));
    CHECK(!snapshot_ref_node(&refs, S("e01"), &node));
    CHECK(!snapshot_ref_node(&refs, S("e012"), &node));
    snapshot_refs_free(&refs);
}

TEST(snapshot_protected_compares_whole_words_in_pairs) {
    Arena *a = arena_new(0);
    u32 *found = NULL;
    const JsonValue *doc = tree(
        a, "{\"backendNodeId\":9,\"nodeName\":\"HTML\",\"children\":["
           "{\"backendNodeId\":1,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"password\"]},"
           "{\"backendNodeId\":2,\"nodeName\":\"INPUT\",\"attributes\":[\"xype\",\"password\"]},"
           "{\"backendNodeId\":3,\"nodeName\":\"INPUT\",\"attributes\":[\"type\",\"xassword\"]},"
           "{\"backendNodeId\":4,\"nodeName\":\"XNPUT\",\"attributes\":[\"type\",\"password\"]},"
           // A value that is the name of the next pair is no name.
           "{\"backendNodeId\":5,\"nodeName\":\"INPUT\",\"attributes\":[\"x\",\"type\","
           "\"password\",\"y\"]}]}");
    CHECK_EQ(snapshot_protected(a, doc, &found), 1);
    CHECK_EQ(found[0], 1);
    arena_free(a);
}

TEST(snapshot_leaves_out_the_roles_that_are_not_for_reading) {
    Arena *a = arena_new(0);
    SnapshotRefs refs = {0};
    SnapshotOptions o = {.title = S("T"), .url = S("http://a.test/x")};
    Str
        text =
            snap(a,
                 "[" AX("1", "1", "RootWebArea", "T", "",
                        "\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\",\"9\",\"10\",\"11\",\"12\","
                        "\"13\"") "," AX("2", "20", "none", "Named none", "",
                                         "") "," AX("3", "21", "InlineTextBox", "Named box", "",
                                                    "") "," AX("4", "22", "LineBreak",
                                                               "Named break", "",
                                                               "") "," AX("5", "23", "",
                                                                          "Named nothing", "", "")
                 // Not the first of their lists: acted on, and with a value.
                 "," AX("6", "24", "tab", "", "", "") "," AX("7", "25", "meter", "", "", "") "," AX(
                     "8", "26", "checkbox", "Off",
                     ",\"properties\":[" PROP_OF("checked", "false") "]",
                     "") "," AX("9", "27", "button", "Open",
                                ",\"properties\":[" PROP_OF("expanded", "true") "]",
                                "") "," AX("10", "28", "button", "Shut",
                                           ",\"properties\":[" PROP_OF("expanded", "false") "]",
                                           "") "," AX("11", "29", "button", "Said",
                                                      ",\"properties\":[" PROP_OF("expanded",
                                                                                  "\"true\"") "]",
                                                      "") "," AX("12", "30",
                                                                 "rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr"
                                                                 "rrrrrrrrrrrr",
                                                                 "Long role", "",
                                                                 "") "," AX("13", "31",
                                                                            "rrrrrrrrrrrrrrrrrrrrrr"
                                                                            "rrrrrrrrrrrrrrrrr",
                                                                            "Role at the bound", "",
                                                                            "") "]",
                 &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  tab \"\" [e1]\n"
                      "  meter \"\" [e2] value=\"\"\n"
                      "  checkbox \"Off\" [e3] unchecked\n"
                      "  button \"Open\" [e4] expanded\n"
                      "  button \"Shut\" [e5] collapsed\n"
                      "  button \"Said\" [e6]\n"
                      "  rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr \"Long role\" [e7]\n"
                      "  rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr \"Role at the bound\" [e8]"));
    snapshot_refs_free(&refs);

    // One part of the page is found by its node, which a node with none is not.
    refs = (SnapshotRefs){0};
    o.root = 1;
    text = snap(
        a,
        "[{\"nodeId\":\"1\",\"role\":{\"value\":\"RootWebArea\"},\"name\":{\"value\":\"T\"},"
        "\"childIds\":[\"2\",\"3\"]}," AX("2", "1", "group", "Part", "", "\"4\"") "," AX(
            "3", "5", "button", "Outside", "", "") "," AX("4", "6", "button", "Inside", "", "") "]",
        &o, &refs);
    CHECK_STR(text, S("page \"T\" http://a.test/x\n"
                      "  group \"Part\" [e1]\n"
                      "    button \"Inside\" [e2]"));
    snapshot_refs_free(&refs);
    arena_free(a);
}
