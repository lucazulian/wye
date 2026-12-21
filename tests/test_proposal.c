// Tests of the comments an agent proposes in its answers about a review (ai/proposal).
#include "test.h"

#include "ai/proposal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Longer than an opening tag can be (1024 bytes in proposal.c).
#define TAG_LONG 1100

TEST(proposal_splits_text_and_blocks) {
    Arena *a = arena_new(0);
    Str said = S("I read the diff.\n\n<wye-comment path=\"src/a.c\" line=\"12\">\nNeeds a "
                 "test.\n</wye-comment>\n\nThat is all.");
    ProposalPart *parts;
    u32 n = proposal_split(a, said, &parts);
    CHECK_EQ(n, 3);
    CHECK_EQ(parts[0].kind, PROPOSAL_TEXT);
    CHECK_STR(parts[0].text, S("I read the diff.\n\n"));
    CHECK_EQ(parts[1].kind, PROPOSAL_BLOCK);
    CHECK_STR(parts[1].p.path, S("src/a.c"));
    CHECK_EQ(parts[1].p.first, 12);
    CHECK_EQ(parts[1].p.last, 12);
    CHECK(!parts[1].p.left);
    CHECK(!parts[1].p.summary);
    CHECK_STR(parts[1].p.text, S("Needs a test."));
    CHECK_EQ(parts[2].kind, PROPOSAL_TEXT);
    CHECK_STR(parts[2].text, S("\n\nThat is all."));
    arena_free(a);
}

TEST(proposal_reads_every_attribute) {
    Arena *a = arena_new(0);
    ProposalPart *parts;
    u32 n = proposal_split(
        a,
        S("<wye-comment side='left' start=\"10\" line=\"14\" id=\"3\" path=\"b c/d.h\" kind=\"x\">"
          "Old.</wye-comment>"),
        &parts);
    CHECK_EQ(n, 1);
    CHECK_EQ(parts[0].kind, PROPOSAL_BLOCK);
    CHECK_STR(parts[0].p.path, S("b c/d.h"));
    CHECK_EQ(parts[0].p.first, 10);
    CHECK_EQ(parts[0].p.last, 14);
    CHECK(parts[0].p.left);
    CHECK_EQ(parts[0].p.id, 3);
    CHECK_STR(parts[0].p.text, S("Old."));
    // A first line after the last one is the last line alone.
    n = proposal_split(a, S("<wye-comment path=\"a\" line=\"4\" start=\"9\">x</wye-comment>"),
                       &parts);
    CHECK_EQ(parts[0].p.first, 4);
    CHECK_EQ(parts[0].p.last, 4);
    arena_free(a);
}

TEST(proposal_summary_needs_no_place) {
    Arena *a = arena_new(0);
    ProposalPart *parts;
    u32 n = proposal_split(a, S("<wye-summary>\nGood, with two remarks.\n</wye-summary>"), &parts);
    CHECK_EQ(n, 1);
    CHECK_EQ(parts[0].kind, PROPOSAL_BLOCK);
    CHECK(parts[0].p.summary);
    CHECK_STR(parts[0].p.text, S("Good, with two remarks."));
    // A place given to a summary is not kept: written again, the summary has none.
    n = proposal_split(a,
                       S("<wye-summary path=\"a.c\" line=\"3\" start=\"2\" side=\"left\" "
                         "id=\"4\">x</wye-summary>"),
                       &parts);
    CHECK_EQ(n, 1);
    CHECK(parts[0].p.summary);
    CHECK_STR(parts[0].p.path, S(""));
    CHECK_EQ(parts[0].p.first, 0);
    CHECK_EQ(parts[0].p.last, 0);
    CHECK(!parts[0].p.left);
    CHECK_EQ(parts[0].p.id, 4);
    arena_free(a);
}

TEST(proposal_bad_blocks_stay_text) {
    Arena *a = arena_new(0);
    const char *bad[] = {
        "<wye-comment line=\"3\">no path</wye-comment>",
        "<wye-comment path=\"a.c\">no line</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"0\">line 0</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"12x\">not a number</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"99999999\">too far</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"3\" side=\"up\">side</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"3\" line=\"4\">twice</wye-comment>",
        "<wye-comment path=\"\" line=\"3\">empty path</wye-comment>",
        "<wye-comment path=\"a\x01.c\" line=\"3\">control</wye-comment>",
        "<wye-comment path=a.c line=3>no quotes</wye-comment>",
        "<wye-comment path=\"a.c\" line=\"3\">   </wye-comment>",
        "<wye-commentary path=\"a.c\" line=\"3\">another tag</wye-commentary>",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        ProposalPart *parts;
        Str s = str_from_cstr(bad[i]);
        u32 n = proposal_split(a, s, &parts);
        CHECK_EQ(n, 1);
        CHECK_EQ(parts[0].kind, PROPOSAL_TEXT);
        CHECK_STR(parts[0].text, s);
    }
    arena_free(a);
}

TEST(proposal_unfinished_block_at_the_end) {
    Arena *a = arena_new(0);
    ProposalPart *parts;
    u32 n =
        proposal_split(a, S("Here:\n<wye-comment path=\"a.c\" line=\"3\">\nHalf of it"), &parts);
    CHECK_EQ(n, 2);
    CHECK_EQ(parts[0].kind, PROPOSAL_TEXT);
    CHECK_EQ(parts[1].kind, PROPOSAL_UNFINISHED);
    CHECK(str_starts_with(parts[1].text, S("<wye-comment")));
    // The tag itself still being written.
    n = proposal_split(a, S("Here: <wye-comment path=\"a"), &parts);
    CHECK_EQ(n, 2);
    CHECK_EQ(parts[1].kind, PROPOSAL_UNFINISHED);
    arena_free(a);
}

TEST(proposal_collect_numbers_and_rewrites) {
    Arena *a = arena_new(0);
    ProposalList *list = arena_alloc_n(a, ProposalList, 1);
    list->count = 0;
    ProposalPart *parts;
    u32 ids[4];
    u32 n = proposal_split(a,
                           S("<wye-comment path=\"a\" line=\"1\">one</wye-comment>"
                             "<wye-comment path=\"a\" line=\"2\">two</wye-comment>"
                             "<wye-summary>all</wye-summary>"),
                           &parts);
    CHECK_EQ(proposal_collect(list, parts, n, 1, ids), 3);
    CHECK_EQ(list->count, 3);
    CHECK_EQ(ids[0], 1);
    CHECK_EQ(ids[1], 2);
    CHECK_EQ(ids[2], 3);
    // id="2" writes proposal 2 again; id="3" on a comment names a summary, so it is a new one.
    n = proposal_split(a,
                       S("<wye-comment id=\"2\" path=\"a\" line=\"2\">better</wye-comment>"
                         "<wye-comment id=\"3\" path=\"a\" line=\"5\">new</wye-comment>"
                         "<wye-comment id=\"9\" path=\"a\" line=\"6\">unknown id</wye-comment>"),
                       &parts);
    CHECK_EQ(proposal_collect(list, parts, n, 4, ids), 3);
    CHECK_EQ(ids[0], 2);
    CHECK_EQ(ids[1], 4);
    CHECK_EQ(ids[2], 5);
    CHECK_EQ(list->count, 5);
    CHECK_STR(list->items[1].p.text, S("better"));
    CHECK(list->items[1].rewritten);
    CHECK_EQ(list->items[1].note, 4);
    CHECK(!list->items[0].rewritten);
    CHECK_EQ(list->items[0].note, 1);
    arena_free(a);
}

TEST(proposal_where_names_the_lines) {
    Arena *a = arena_new(0);
    Proposal p = {.path = S("src/a.c"), .first = 10, .last = 12};
    CHECK_STR(proposal_where(a, &p), S("src/a.c:10-12"));
    p.first = 12;
    p.left = true;
    CHECK_STR(proposal_where(a, &p), S("src/a.c:12 (removed lines)"));
    p.summary = true;
    CHECK_STR(proposal_where(a, &p), S("the summary"));
    arena_free(a);
}

TEST(proposal_brief_names_the_blocks) {
    CHECK(strstr(proposal_brief(true), "<wye-comment") != NULL);
    CHECK(strstr(proposal_brief(true), "<wye-summary>") != NULL);
    CHECK(strstr(proposal_brief(false), "id=\\\"N\\\"") == NULL);
    CHECK(strstr(proposal_brief(false), "id=\"N\"") != NULL);
}

// One block of `said` as it parses: 1 a block, 0 text only, 2 still being written.
static int block_of(Str said, Proposal *p) {
    ArenaMark scratch = scratch_begin(NULL);
    ProposalPart *parts;
    u32 n = proposal_split(scratch.arena, said, &parts);
    int got = 0;
    for (u32 i = 0; i < n; i++) {
        if (parts[i].kind == PROPOSAL_BLOCK) {
            got = 1;
            if (p) *p = parts[i].p;
        } else if (parts[i].kind == PROPOSAL_UNFINISHED && !got) {
            got = 2;
        }
    }
    scratch_end(scratch);
    return got;
}

TEST(proposal_attributes_at_their_bounds) {
    static const struct {
        const char *said;
        int block;
    } k_cases[] = {
        // Blanks of every kind, one or several, between the attributes.
        {"<wye-comment\tpath=\"a\"\nline=\"1\"\r>x</wye-comment>", 1},
        {"<wye-comment\npath=\"a\"  line=\"1\">x</wye-comment>", 1},
        {"<wye-comment path='a' line='1'>x</wye-comment>", 1},
        {"<wye-comment path=\"a\" line=1>x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1>x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line>x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=>x</wye-comment>", 0},
        {"<wye-comment path=\"a\" Line=\"1\">x</wye-comment>", 0},
        // Names the parser does not know, a to z and _, are passed over.
        {"<wye-comment a=\"1\" z=\"2\" my_note=\"3\" path=\"a\" line=\"1\">x</wye-comment>", 1},
        // Line numbers: 1 to 9999999, seven digits at most.
        {"<wye-comment path=\"a\" line=\"0\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1a\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"9999999\">x</wye-comment>", 1},
        {"<wye-comment path=\"a\" line=\"999999\">x</wye-comment>", 1},
        {"<wye-comment path=\"a\" line=\"10000000\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"0000001\">x</wye-comment>", 1},
        {"<wye-comment path=\"a\" line=\"00000001\">x</wye-comment>", 0},
        // Paths: printable and UTF-8.
        {"<wye-comment path=\"a b~\" line=\"1\">x</wye-comment>", 1},
        {"<wye-comment path=\"\x1f\" line=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\x01\" line=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\x7f\" line=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"\xc3\xa9\" line=\"1\">x</wye-comment>", 1},
        {"<wye-comment path=\"\xff\" line=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"\" line=\"1\">x</wye-comment>", 0},
        // A value given twice.
        {"<wye-comment path=\"a\" path=\"b\" line=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" line=\"2\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"2\" start=\"1\" start=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" side=\"left\" side=\"left\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" id=\"1\" id=\"1\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" side=\"up\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" start=\"0\">x</wye-comment>", 0},
        {"<wye-comment path=\"a\" line=\"1\" id=\"0\">x</wye-comment>", 0},
        {"<wye-summary id=\"2\">x</wye-summary>", 1},
        {"<wye-summary x>x</wye-summary>", 0},
        {"<wye-summary id=\"2\" id=\"3\">x</wye-summary>", 0},
        // The tag's name ends at a blank or its >.
        {"<wye-comment>x</wye-comment>", 0},
        {"<wye-commentary path=\"a\" line=\"1\">x</wye-commentary>", 0},
        {"<wye-comment\npath=\"a\" line=\"1\">x</wye-comment>", 1},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        int got = block_of(str_from_cstr(k_cases[i].said), NULL);
        if (got != k_cases[i].block) printf("    case %zu: %s\n", i, k_cases[i].said);
        CHECK_EQ(got, k_cases[i].block);
    }
}

TEST(proposal_path_of_the_longest_length) {
    char said[PROPOSAL_PATH_MAX + 64];
    for (int extra = 0; extra <= 1; extra++) {
        usize len = PROPOSAL_PATH_MAX + (usize)extra;
        char path[PROPOSAL_PATH_MAX + 2];
        memset(path, 'p', len);
        path[len] = 0;
        snprintf(said, sizeof said, "<wye-comment path=\"%s\" line=\"1\">x</wye-comment>", path);
        CHECK_EQ(block_of(str_from_cstr(said), NULL), extra ? 0 : 1);
    }
}

TEST(proposal_first_and_last_lines) {
    Proposal p = {0};
    CHECK_EQ(block_of(S("<wye-comment path=\"a\" line=\"4\" start=\"4\">x</wye-comment>"), &p), 1);
    CHECK_EQ(p.first, 4);
    CHECK_EQ(p.last, 4);
    CHECK_EQ(block_of(S("<wye-comment path=\"a\" line=\"4\" start=\"9\">x</wye-comment>"), &p), 1);
    CHECK_EQ(p.first, 4);
    CHECK_EQ(block_of(S("<wye-comment path=\"a\" line=\"4\" side=\"right\">x</wye-comment>"), &p),
             1);
    CHECK(!p.left);
    CHECK_EQ(block_of(S("<wye-comment path=\"a\" line=\"4\" side=\"left\">x</wye-comment>"), &p),
             1);
    CHECK(p.left);
}

TEST(proposal_blocks_cut_off) {
    // The name alone at the very end: the answer is still coming.
    CHECK_EQ(block_of(S("Here: <wye-comment"), NULL), 2);
    CHECK_EQ(block_of(S("Here: <wye-comment path=\"a\""), NULL), 2);
    // An opening tag longer than a tag can be, with or without its >, is text.
    char said[TAG_LONG];
    usize n = (usize)snprintf(said, sizeof said, "<wye-comment path=\"a\" line=\"1\"");
    memset(said + n, ' ', sizeof said - n);
    CHECK_EQ(block_of((Str){said, sizeof said}, NULL), 0);
    char closed[TAG_LONG + 32];
    memcpy(closed, said, sizeof said);
    memcpy(closed + sizeof said, ">x</wye-comment>", 16);
    CHECK_EQ(block_of((Str){closed, sizeof said + 16}, NULL), 0);
    // One never closed, followed by one that is: the first is text.
    ArenaMark scratch = scratch_begin(NULL);
    ProposalPart *parts;
    u32 count = proposal_split(scratch.arena,
                               S("<wye-comment path=\"a\" line=\"1\">open\n<wye-comment path=\"b\" "
                                 "line=\"2\">closed</wye-comment>"),
                               &parts);
    CHECK_EQ(count, 2);
    CHECK_EQ(parts[0].kind, PROPOSAL_TEXT);
    CHECK_STR(parts[0].text, S("<wye-comment path=\"a\" line=\"1\">open\n"));
    CHECK_EQ(parts[1].kind, PROPOSAL_BLOCK);
    CHECK_STR(parts[1].p.path, S("b"));
    scratch_end(scratch);
}

TEST(proposal_collect_when_full) {
    ProposalList *list = calloc(1, sizeof *list);
    ASSERT(list);
    ArenaMark scratch = scratch_begin(NULL);
    ProposalPart *parts;
    u32 n = proposal_split(scratch.arena, S("<wye-comment path=\"a\" line=\"1\">x</wye-comment>"),
                           &parts);
    u32 id = 99;
    for (u32 i = 0; i < PROPOSALS_MAX; i++) proposal_collect(list, parts, n, i, &id);
    CHECK_EQ(id, PROPOSALS_MAX);
    CHECK_EQ(list->count, PROPOSALS_MAX);
    CHECK_EQ(proposal_collect(list, parts, n, 0, &id), 1);
    CHECK_EQ(id, 0);
    CHECK_EQ(list->count, PROPOSALS_MAX);
    // The last one can still be written again.
    n = proposal_split(scratch.arena,
                       S("<wye-comment path=\"a\" line=\"2\" id=\"256\">y</wye-comment>"), &parts);
    proposal_collect(list, parts, n, 7, &id);
    CHECK_EQ(id, PROPOSALS_MAX);
    CHECK_EQ(list->items[PROPOSALS_MAX - 1].p.last, 2);
    CHECK(list->items[PROPOSALS_MAX - 1].rewritten);
    scratch_end(scratch);
    free(list);
}

TEST(proposal_cut_off_at_the_bounds_of_a_tag) {
    // A short tag still being written after a long answer is still being written.
    char said[TAG_LONG + 64];
    memset(said, 'w', TAG_LONG);
    memcpy(said + TAG_LONG, " <wye-comment path=\"a\"", 22);
    CHECK_EQ(block_of((Str){said, TAG_LONG + 22}, NULL), 2);
    // With no '>': up to 1023 bytes after the name it may still come, from 1024 it will not.
    char tag[12 + 1024];
    memcpy(tag, "<wye-comment", 12);
    memset(tag + 12, ' ', 1024);
    CHECK_EQ(block_of((Str){tag, 12 + 1023}, NULL), 2);
    CHECK_EQ(block_of((Str){tag, 12 + 1024}, NULL), 0);
    // An attribute with no name.
    CHECK_EQ(block_of(S("<wye-comment path=\"a\" line=\"1\" =\"x\">x</wye-comment>"), NULL), 0);
    // One never closed, then another never closed: the first is text, the second still coming.
    ArenaMark scratch = scratch_begin(NULL);
    ProposalPart *parts;
    u32 n = proposal_split(scratch.arena, S("<wye-comment path=\"a\" line=\"1\">x <wye-summary>y"),
                           &parts);
    CHECK_EQ(n, 2);
    CHECK_EQ(parts[0].kind, PROPOSAL_TEXT);
    CHECK_STR(parts[0].text, S("<wye-comment path=\"a\" line=\"1\">x "));
    CHECK_EQ(parts[1].kind, PROPOSAL_UNFINISHED);
    CHECK_STR(parts[1].text, S("<wye-summary>y"));
    scratch_end(scratch);
}

// A text with a NUL byte in it is written whole: a model's answer is any bytes.
TEST(proposal_format_keeps_a_nul_in_the_text) {
    Arena *a = arena_new(0);
    Str text = {"before\0after", 12};
    Proposal summary = {.summary = true, .text = text};
    Proposal comment = {.path = S("a.c"), .first = 3, .last = 3, .text = text};
    const Proposal *both[] = {&summary, &comment};
    for (usize i = 0; i < ARRAY_LEN(both); i++) {
        ProposalPart *parts;
        CHECK_EQ(proposal_split(a, proposal_format(a, both[i]), &parts), 1);
        CHECK_EQ(parts[0].kind, PROPOSAL_BLOCK);
        CHECK_STR(parts[0].p.text, text);
    }
    arena_free(a);
}
